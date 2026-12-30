#ifndef DS_ALGO_NUMERIC_H
#define DS_ALGO_NUMERIC_H

/*
 * Number theory and small numerics.
 *
 * ds_mulmod falls back to double-and-add when the product could exceed
 * unsigned long. ds_is_prime uses deterministic Miller-Rabin bases for
 * inputs up to 64 bits. For larger inputs a positive result is probable.
 *
 * ds_sieve marks primes below n in a caller byte array (Eratosthenes,
 * odd-only inner loop) and returns how many there are.
 *
 * ds_kahan_sum is Neumaier's compensated summation. ds_welford_t computes
 * running mean and variance in one pass without catastrophic cancellation.
 */

#include <dsa/core/status.h>
#include <dsa/core/boolean.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

unsigned long ds_gcd(unsigned long a, unsigned long b);
unsigned long ds_binary_gcd(unsigned long a, unsigned long b);
ds_status_t ds_lcm(unsigned long a, unsigned long b, unsigned long *out);
/* Nonnegative gcd and signed coefficients x, y with a*x + b*y = gcd.
 * out_gcd is required, the coefficient outputs are optional. Both zero
 * inputs give gcd 0, x = 1, y = 0. Handles the full range of long. */
ds_status_t ds_ext_gcd_ex(long a, long b, unsigned long *out_gcd,
                          long *out_x, long *out_y);
/* Returns -1 without changing the coefficients if the gcd exceeds LONG_MAX. */
long ds_ext_gcd(long a, long b, long *out_x, long *out_y);
unsigned long ds_mulmod(unsigned long a, unsigned long b, unsigned long m);
unsigned long ds_powmod(unsigned long base, unsigned long exponent,
                        unsigned long m);
ds_status_t ds_modinv(unsigned long a, unsigned long m, unsigned long *out);
unsigned long ds_isqrt(unsigned long n);
bool ds_is_prime(unsigned long n);
size_t ds_sieve(unsigned char *is_prime, size_t n);

double ds_kahan_sum(const double *values, size_t count);

typedef struct ds_welford {
  size_t count;
  double mean;
  double m2;
} ds_welford_t;

void ds_welford_init(ds_welford_t *w);
/* The checked form reports a full sample counter as DS_ERR_OVERFLOW.
 * Both forms leave the accumulator unchanged in that case. */
ds_status_t ds_welford_add_ex(ds_welford_t *w, double x);
void ds_welford_add(ds_welford_t *w, double x);
double ds_welford_mean(const ds_welford_t *w);
double ds_welford_variance(const ds_welford_t *w);
double ds_welford_sample_variance(const ds_welford_t *w);

#ifdef __cplusplus
}
#endif

#endif /* DS_ALGO_NUMERIC_H */
