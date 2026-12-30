/* Start with set membership, then count bits and look up symbols. */
#include <dsa/structures/bitset.h>
#include <dsa/structures/bitvector.h>
#include <dsa/structures/wavelet_tree.h>
#include <stdio.h>
#include <stdlib.h>

static ds_status_t bitset_demo(void) {
  ds_bitset_t *bs;
  size_t i;
  ds_status_t status = ds_bitset_create_context(64, NULL, &bs);
  if (status != DS_OK) {
    return status;
  }

  for (i = 0; i < 64; ++i) {
    if (i % 5 == 0) {
      status = ds_bitset_set(bs, i);
      if (status != DS_OK) {
        ds_bitset_destroy(bs);
        return status;
      }
    }
  }
  printf("bitset: %lu bits set, bit 10 = %d, bit 11 = %d\n",
         (unsigned long)ds_bitset_count(bs), ds_bitset_test(bs, 10) ? 1 : 0,
         ds_bitset_test(bs, 11) ? 1 : 0);
  ds_bitset_destroy(bs);
  return DS_OK;
}

static ds_status_t bitvector_demo(void) {
  ds_bitvector_t *bv;
  size_t i;
  ds_status_t status = ds_bitvector_create_context(32, NULL, &bv);
  if (status != DS_OK) {
    return status;
  }

  /* set even positions, then freeze with build() to enable rank/select */
  for (i = 0; i < 32; ++i) {
    if (i % 2 == 0) {
      status = ds_bitvector_set(bv, i, true);
      if (status != DS_OK) {
        ds_bitvector_destroy(bv);
        return status;
      }
    }
  }
  status = ds_bitvector_build(bv);
  if (status != DS_OK) {
    ds_bitvector_destroy(bv);
    return status;
  }

  /* rank1(i) = set bits in [0, i); select1(k) = position of the k-th set bit
   */
  printf("bitvector: ones=%lu, rank1(10)=%lu, select1(3)=%lu\n",
         (unsigned long)ds_bitvector_count_ones(bv),
         (unsigned long)ds_bitvector_rank1(bv, 10),
         (unsigned long)ds_bitvector_select1(bv, 3));
  ds_bitvector_destroy(bv);
  return DS_OK;
}

static ds_status_t wavelet_demo(void) {
  /* symbols over an alphabet [0, 6) */
  const size_t seq[] = {3, 1, 4, 1, 5, 2, 1, 4, 3};
  ds_wavelet_tree_t *wt;
  ds_status_t status = ds_wavelet_tree_create_context(seq, 9, 6, NULL, &wt);
  if (status != DS_OK) {
    return status;
  }

  /* access(i) returns the symbol; rank(c, i) counts c in the prefix [0, i);
   * quantile(l, r, k) is the k-th smallest symbol in [l, r) */
  printf("wavelet: access(2)=%lu, rank(1, 9)=%lu, quantile([0,9), 4)=%lu\n",
         (unsigned long)ds_wavelet_tree_access(wt, 2),
         (unsigned long)ds_wavelet_tree_rank(wt, 1, 9),
         (unsigned long)ds_wavelet_tree_quantile(wt, 0, 9, 4));
  ds_wavelet_tree_destroy(wt);
  return DS_OK;
}

int main(void) {
  ds_status_t status = bitset_demo();
  if (status == DS_OK) {
    status = bitvector_demo();
  }
  if (status == DS_OK) {
    status = wavelet_demo();
  }
  if (status != DS_OK) {
    fprintf(stderr, "Could not build index (%s)\n", ds_status_name(status));
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
