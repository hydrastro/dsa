#ifndef DS_LSM_TREE_H
#define DS_LSM_TREE_H

/*
 * Log-structured merge tree (O'Neil et al., 1996) over byte-string keys,
 * assembled from dsa/structures/sstable.h. Keys and values use one octet
 * per unsigned char. Elements above 255 return DS_ERR_RANGE before a
 * record enters the log or memtable. A page store transports one image
 * octet per C byte. Persistent counters use at most 64 value bits.
 *
 *   memtable   sorted in memory, absorbing puts and deletes (tombstones):
 *              a skip list (DS_LSM_MEMTABLE_SKIPLIST, the default:
 *              O(log n) expected per put) or a sorted array of entry
 *              pointers (DS_LSM_MEMTABLE_ARRAY: binary search, O(n)
 *              pointer moves per new key, compact for small memtables)
 *   level 0    the most recent flushed tables, newest first, ranges may
 *              overlap; when more than l0_tables accumulate they are
 *              merged with level 1
 *   level i>0  one sorted table each (a leveled run); when level i grows
 *              past memtable_bytes * l0_tables * fanout^(i-1) bytes it is
 *              merged into level i+1
 *
 * Compaction and iteration merge sorted inputs with stable tournaments.
 * A newer source wins a tie. Compaction retains deletion markers until
 * it reaches the deepest occupied level. Iterators skip deleted keys.
 * A lookup checks the memtable and then each table newest first. Each
 * table can use the built-in Bloom filter, an AMQ backend with images
 * (dsa/structures/amq_iface.h), or no filter (DS_LSM_NO_FILTER).
 *
 * Key order: config.comparator (NULL: bytewise) orders the memtable, the
 * merges and the iterators, and is recorded in every table it writes (see
 * dsa/structures/sstable.h); the comparator is copied into lsm->cmp at init
 * and the caller's pointer is not kept (config.comparator reads NULL
 * afterwards). Tables with a custom comparator carry filters only with
 * config.key_hash, a hash consistent with it (copied the same way into
 * lsm->key_hash).
 *
 * The memtable flush threshold counts keys, values and entry headers.
 * Skip-list links are separate. Level i > 0 has a target size of
 * memtable_bytes * l0_tables * fanout^(i-1). Level zero uses a table count.
 *
 * Persistence
 *
 * With a page store, immutable tables occupy contiguous runs. An alternating
 * pair of slot pages names the manifest and the start of the update log.
 * Without a store the tree stays in memory.
 *
 * ds_lsm_sync writes pending log records and syncs the store. A partial
 * log page alternates between two locations with versions and checksums.
 * Full pages are sealed. A retry of a failed sync completes that sync
 * before reusing a location that can still hold a synced record. Pages
 * seal before their version wraps. Sequence and index exhaustion return
 * DS_ERR_OVERFLOW.
 *
 * A flush writes tables and a fresh manifest, syncs them, writes the
 * alternate slot, and syncs again. This starts an empty log. The allocator
 * excludes live extents during staging. Only complete runs can enter a
 * manifest. A failure during slot publication requires reopening the tree.
 * Durability depends on the page store's DS_PAGE_STORE_DURABLE_SYNC trait.
 * The stdio store uses fflush. Destroy does not sync pending updates.
 *
 * Recovery tries the newest valid slot first. I/O failures propagate.
 * The log is replayed page by page, retaining an incomplete record across
 * pages and discarding an incomplete final record. The recovered memtable
 * is flushed after replay. Overlapping extents and cyclic chains are invalid.
 * An empty store starts with an initialization marker. An identifiable
 * interrupted initialization can restart. A nonempty store with neither a
 * valid slot nor an identifiable marker is refused.
 *
 * Out-of-core operation
 *
 * With out_of_core enabled, the reader retains indexes and filters and
 * reads blocks through a pager per table. Flush and compaction send each
 * completed block directly to free pages. Before publication the reader
 * checks the new image using the same limits as during recovery. The log
 * buffer also triggers a flush at memtable_bytes, even on repeated updates
 * of one key. The threshold is checked after an update. Budget separately
 * for the memtable, metadata, filter hashes, active input blocks and caches.
 *
 * Values returned by get last until mutation, and in out_of_core mode until
 * the next get. Iterator views last until that iterator moves or the tree is
 * modified. Memory comes from the context.
 */

#include <dsa/core/context.h>
#include <dsa/core/status.h>
#include <dsa/core/iter.h>
#include <dsa/structures/pager.h>
#include <dsa/structures/sstable.h>
#include <dsa/core/boolean.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DS_LSM_MAX_LEVELS 24
#define DS_LSM_NO_FILTER ((size_t) - 1) /* bits_per_key: no Bloom filter */

typedef enum ds_lsm_memtable {
  DS_LSM_MEMTABLE_SKIPLIST = 0,
  DS_LSM_MEMTABLE_ARRAY = 1
} ds_lsm_memtable_t;

typedef struct ds_lsm_config {
  size_t memtable_bytes; /* 0: 1 MiB */
  size_t l0_tables;      /* 0: 4, at most 63 */
  size_t fanout;         /* 0: 10 */
  size_t block_size;     /* sstable settings (0: defaults) */
  size_t restart_interval;
  size_t bits_per_key; /* 0: 10; DS_LSM_NO_FILTER: none */
  /* an AMQ backend for the table filters instead of the built-in Bloom
   * filter (bits_per_key must then be 0), with its fp_bits (0: default) */
  const ds_amq_ops_t *filter;
  unsigned filter_fp_bits;
  ds_lsm_memtable_t memtable;
  const ds_sstable_comparator_t *comparator; /* NULL: bytewise */
  /* with a custom comparator, a key hash consistent with it, so tables
   * keep their filters (dsa/structures/sstable.h); NULL: no filters for custom
   * orders */
  const ds_sstable_key_hash_t *key_hash;
  ds_context_t *context;
  /* persistence (see above): a page store with 128 .. 2^32-1-byte pages, and
   * how many updates trigger a sync of the log (0: only ds_lsm_sync and
   * flushes) */
  ds_page_store_t *store;
  size_t sync_every;
  /* Stream data blocks in both directions. Requires a page store. Zero
   * frames means two. The pager defaults to Robin Hood hashing and LRU.
   * Limits apply to each encoded table, including new output. */
  bool out_of_core;
  size_t read_cache_frames;
  const ds_map_ops_t *read_cache_map;
  const ds_replacement_ops_t *read_cache_policy;
  size_t max_table_metadata_bytes; /* zero: format limit */
  size_t max_table_block_bytes;    /* zero: format limit */
} ds_lsm_config_t;

struct ds_lsm_table_reader;

typedef struct ds_lsm_table {
  unsigned char *data;
  size_t len;
  ds_sstable_t table;
  unsigned long page; /* where the store keeps it (pages > 0) */
  unsigned long pages;
  struct ds_lsm_table_reader *reader; /* owned pager and source state */
} ds_lsm_table_t;

/* pages of the store in use, and the newest manifest referencing them */
typedef struct ds_lsm_extent {
  unsigned long start;
  unsigned long pages;
  unsigned long seq;
} ds_lsm_extent_t;

typedef struct ds_lsm {
  ds_lsm_config_t config;
  ds_sstable_comparator_t cmp;    /* copied from config.comparator */
  ds_sstable_key_hash_t key_hash; /* copied from config.key_hash */
  void **mem;                     /* array memtable: sorted entries */
  size_t mem_count;
  size_t mem_capacity;
  size_t mem_bytes;
  void *skip_head; /* skip-list memtable */
  size_t skip_level;
  unsigned long skip_rng;
  ds_lsm_table_t *l0; /* newest first */
  size_t l0_count;
  ds_lsm_table_t levels[DS_LSM_MAX_LEVELS]; /* levels[0] is level 1 */
  unsigned long flushes;
  unsigned long compactions;
  bool sync_failed; /* retry the store sync before overwriting a log image */
  /* persistence: the published manifest's sequence, the pages in use, and
   * the log (records not yet written, the page being filled) */
  unsigned long seq;
  ds_lsm_extent_t *extents;
  size_t extent_count;
  size_t extent_capacity;
  unsigned long log_id;    /* the sequence that started the log */
  unsigned long log_head;  /* first page pair */
  unsigned long log_slot;  /* page pair being filled */
  unsigned long log_index; /* its position in the chain */
  unsigned long log_next;  /* the pair that follows it */
  unsigned long log_version;
  int log_written;         /* the page being filled has been written */
  int log_dirty;           /* and holds records since */
  unsigned char *log_page; /* its image */
  size_t log_used;         /* payload bytes in it */
  unsigned char *pending;  /* records not yet written */
  size_t pending_len;
  size_t pending_capacity;
  size_t unsynced; /* updates since the last sync */
  int replaying;
  int broken; /* a publish failed after its slot write: reopen the tree */
} ds_lsm_t;

typedef struct ds_lsm_iter {
  ds_lsm_t *lsm;
  size_t sources;
  ds_sstable_iter_t *iters; /* one per table */
  size_t mem_pos;           /* array memtable cursor */
  void *mem_node;           /* skip-list memtable cursor */
  size_t current;           /* winning source, (size_t)-1 when exhausted */
  const unsigned char *key;
  size_t key_len;
  const unsigned char *value;
  size_t value_len;
  ds_status_t error;
} ds_lsm_iter_t;

void ds_lsm_config_init(ds_lsm_config_t *config);
/* DS_ERR_INVALID for an unknown memtable kind, an invalid comparator,
 * incomplete filter operations or setting both bits_per_key and filter.
 * A filter backend without image support gives DS_ERR_UNSUPPORTED. */
ds_status_t ds_lsm_init(ds_lsm_t *lsm, const ds_lsm_config_t *config);
void ds_lsm_destroy(ds_lsm_t *lsm);
/* An out-of-core record too large for a block on its own is rejected with
 * DS_ERR_OVERFLOW before logging. An aggregate metadata limit can still
 * cause a later flush to fail. The next update may trigger maintenance.
 * Persistence errors from an automatic flush or sync are returned. The
 * update may already be visible in memory: an error is not a rollback.
 * Retry sync/flush unless broken is set; an ambiguous manifest publication
 * marks the tree broken and requires destroy/reopen before more writes.
 * No crash durability beyond the page store's sync trait is promised. */
ds_status_t ds_lsm_put(ds_lsm_t *lsm, const void *key, size_t key_len,
                       const void *value, size_t value_len);
ds_status_t ds_lsm_delete(ds_lsm_t *lsm, const void *key, size_t key_len);
/* Returned bytes are borrowed. With out_of_core, valid until the next get
 * or any mutation/destroy; otherwise until mutation/destroy. Reads and writes
 * on the same tree require external synchronization. */
ds_status_t ds_lsm_get(ds_lsm_t *lsm, const void *key, size_t key_len,
                       const unsigned char **out_value, size_t *out_len);
/* Move the memtable to level zero, compact as needed and publish to the
 * store. A failed compaction leaves its inputs readable. A retry resumes
 * pending work even after the memtable moved or a log sync succeeded. */
ds_status_t ds_lsm_flush(ds_lsm_t *lsm);
/* with a store: write the log records not yet written and sync, so every
 * update so far is covered by the store's sync guarantee; DS_OK without a
 * store. A broken tree returns DS_ERR_STATE, including for an empty flush. */
ds_status_t ds_lsm_sync(ds_lsm_t *lsm);
/* merge everything into one table at the deepest level */
ds_status_t ds_lsm_compact_all(ds_lsm_t *lsm);
size_t ds_lsm_table_count(const ds_lsm_t *lsm);

/* Stream the current live entries, including unflushed updates, into an
 * independent SSTable. This scans the tree without flushing, syncing or
 * changing its logical contents. Keep the tree unchanged for the duration.
 * NULL options inherit the tree's table settings. Explicit options select
 * the output encoding and filter, with the same ordering as the tree.
 * The sink supplies its own size limits. Use a separate destination and
 * discard partial output on error. Only DS_OK sets *out_len. */
ds_status_t ds_lsm_export_sstable(ds_lsm_t *lsm,
                                  const ds_sstable_options_t *options,
                                  const ds_sstable_sink_t *sink,
                                  size_t *out_len);

/* The memtable alone needs no cursor allocation. With tables, a winner tree
 * selects heads in O(log k) per consumed record for k sources. Seek accepts
 * the current key or value as input. On a read error the current view is
 * cleared and next repeats the error until first or seek repositions.
 * Movement on an active cursor returns DS_ERR_STATE. Destroy it only when
 * idle. The tree and all underlying sources must remain unchanged. */
ds_status_t ds_lsm_iter_init(ds_lsm_iter_t *it, ds_lsm_t *lsm);
void ds_lsm_iter_destroy(ds_lsm_iter_t *it);
ds_status_t ds_lsm_iter_first(ds_lsm_iter_t *it);
ds_status_t ds_lsm_iter_seek(ds_lsm_iter_t *it, const void *key,
                             size_t key_len);
ds_status_t ds_lsm_iter_next(ds_lsm_iter_t *it);
bool ds_lsm_iter_valid(const ds_lsm_iter_t *it);
/* Borrow an initialized iterator. First advance starts at the first live
 * key, skipping obsolete versions and tombstones. An advance may perform
 * I/O. Use cursor only through this adapter until ds_iter_destroy, then
 * destroy the native iterator separately. Keep the tree unchanged. */
ds_status_t ds_lsm_as_iter(ds_lsm_iter_t *cursor, ds_iter_t *it);

#ifdef __cplusplus
}
#endif

#endif /* DS_LSM_TREE_H */
