#ifndef DS_PERSISTENT_RBT_H
#define DS_PERSISTENT_RBT_H

#include <dsa/core/common.h>

#include <dsa/core/context.h>
#include <dsa/core/status.h>
#include <dsa/core/boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ds_prbt;
struct ds_prbt_version;
typedef struct ds_prbt ds_prbt_t;
typedef struct ds_prbt_version ds_prbt_version_t;

typedef int (*ds_prbt_compare_func_t)(void *a, void *b, void *user);
typedef void *(*ds_prbt_clone_func_t)(void *ptr, void *user);
typedef ds_status_t (*ds_prbt_clone_ex_func_t)(void *ptr, void *user,
                                               void **out);
typedef void (*ds_prbt_destroy_func_t)(void *ptr, void *user);
typedef bool (*ds_prbt_visit_func_t)(void *key, void *value, void *user);

typedef struct ds_prbt_config {
  ds_prbt_compare_func_t compare;
  ds_prbt_clone_func_t clone_key;
  ds_prbt_clone_func_t clone_value;
  ds_prbt_destroy_func_t destroy_key;
  ds_prbt_destroy_func_t destroy_value;
  void *user;
  ds_context_t *context;
  ds_prbt_clone_ex_func_t clone_key_ex;
  ds_prbt_clone_ex_func_t clone_value_ex;
} ds_prbt_config_t;

/* Initialize the config before setting fields. Each field is borrowed
 * unless cloned. A destructor requires a clone. Choose at most one clone
 * form per field. A pointer clone returning NULL for non-NULL input fails.
 * Checked clones may return DS_OK with NULL. They clean up their own
 * failures. Negative statuses propagate and positive ones are rejected.
 *
 * The root is borrowed. Each successful edit produces an owned version.
 * Release owned and retained versions through their creating tree before
 * destroying it. Versions from another tree are rejected. Synchronize
 * changes to shared references externally.
 *
 * Checked edits set *out to NULL on failure and leave the base intact.
 * Use a separate output variable to keep your base handle. Insertion
 * returns DS_OK for a new key and DS_EXISTS for replacement (the original
 * key is kept). Missing removal returns DS_NOT_FOUND and deleting an
 * extreme of an empty tree returns DS_EMPTY. */
ds_status_t ds_prbt_create_ex(const ds_prbt_config_t *config, ds_prbt_t **out);
ds_status_t ds_prbt_insert_ex(ds_prbt_t *tree, ds_prbt_version_t *base,
                              void *key, void *value, ds_prbt_version_t **out);
ds_status_t ds_prbt_remove_ex(ds_prbt_t *tree, ds_prbt_version_t *base,
                              void *key, ds_prbt_version_t **out);
ds_status_t ds_prbt_delete_min_ex(ds_prbt_t *tree, ds_prbt_version_t *base,
                                  ds_prbt_version_t **out);
ds_status_t ds_prbt_delete_max_ex(ds_prbt_t *tree, ds_prbt_version_t *base,
                                  ds_prbt_version_t **out);

void ds_prbt_config_init(ds_prbt_config_t *config);
ds_prbt_t *ds_prbt_create(const ds_prbt_config_t *config);
void ds_prbt_destroy(ds_prbt_t *tree);
ds_prbt_version_t *ds_prbt_root(ds_prbt_t *tree);
ds_prbt_version_t *ds_prbt_insert(ds_prbt_t *tree, ds_prbt_version_t *base,
                                  void *key, void *value);
ds_status_t ds_prbt_get(ds_prbt_t *tree, ds_prbt_version_t *version, void *key,
                        void **out_value);
ds_prbt_version_t *ds_prbt_remove(ds_prbt_t *tree, ds_prbt_version_t *base,
                                  void *key);
ds_prbt_version_t *ds_prbt_delete_min(ds_prbt_t *tree,
                                      ds_prbt_version_t *base);
ds_prbt_version_t *ds_prbt_delete_max(ds_prbt_t *tree,
                                      ds_prbt_version_t *base);
ds_status_t ds_prbt_visit(ds_prbt_t *tree, ds_prbt_version_t *version,
                          ds_prbt_visit_func_t visit, void *user);
ds_status_t ds_prbt_visit_range(ds_prbt_t *tree, ds_prbt_version_t *version,
                                void *lower, void *upper,
                                ds_prbt_visit_func_t visit, void *user);
ds_status_t ds_prbt_floor(ds_prbt_t *tree, ds_prbt_version_t *version,
                          void *key, void **out_key, void **out_value);
ds_status_t ds_prbt_ceiling(ds_prbt_t *tree, ds_prbt_version_t *version,
                            void *key, void **out_key, void **out_value);
ds_status_t ds_prbt_predecessor(ds_prbt_t *tree, ds_prbt_version_t *version,
                                void *key, void **out_key, void **out_value);
ds_status_t ds_prbt_successor(ds_prbt_t *tree, ds_prbt_version_t *version,
                              void *key, void **out_key, void **out_value);
ds_status_t ds_prbt_rank(ds_prbt_t *tree, ds_prbt_version_t *version,
                         void *key, size_t *out_rank);
ds_status_t ds_prbt_select(ds_prbt_t *tree, ds_prbt_version_t *version,
                           size_t rank, void **out_key, void **out_value);
size_t ds_prbt_size(ds_prbt_version_t *version);
ds_status_t ds_prbt_validate(ds_prbt_t *tree, ds_prbt_version_t *version);
ds_status_t ds_prbt_version_retain(ds_prbt_version_t *version);
void ds_prbt_version_release(ds_prbt_t *tree, ds_prbt_version_t *version);

#ifdef __cplusplus
}
#endif

#endif /* DS_PERSISTENT_RBT_H */
