#include "core/octets.h"
#include <dsa/algorithms/hash.h>
#include <string.h>

#define M32 0xFFFFFFFFUL

/* CRC-32, reflected polynomial 0xEDB88320. */
#if DS_NATIVE_OCTETS && !defined(DS_CRC32_SMALL)
static const unsigned long hash_crc32_table[256] = {
    0x00000000UL, 0x77073096UL, 0xEE0E612CUL, 0x990951BAUL, 0x076DC419UL,
    0x706AF48FUL, 0xE963A535UL, 0x9E6495A3UL, 0x0EDB8832UL, 0x79DCB8A4UL,
    0xE0D5E91EUL, 0x97D2D988UL, 0x09B64C2BUL, 0x7EB17CBDUL, 0xE7B82D07UL,
    0x90BF1D91UL, 0x1DB71064UL, 0x6AB020F2UL, 0xF3B97148UL, 0x84BE41DEUL,
    0x1ADAD47DUL, 0x6DDDE4EBUL, 0xF4D4B551UL, 0x83D385C7UL, 0x136C9856UL,
    0x646BA8C0UL, 0xFD62F97AUL, 0x8A65C9ECUL, 0x14015C4FUL, 0x63066CD9UL,
    0xFA0F3D63UL, 0x8D080DF5UL, 0x3B6E20C8UL, 0x4C69105EUL, 0xD56041E4UL,
    0xA2677172UL, 0x3C03E4D1UL, 0x4B04D447UL, 0xD20D85FDUL, 0xA50AB56BUL,
    0x35B5A8FAUL, 0x42B2986CUL, 0xDBBBC9D6UL, 0xACBCF940UL, 0x32D86CE3UL,
    0x45DF5C75UL, 0xDCD60DCFUL, 0xABD13D59UL, 0x26D930ACUL, 0x51DE003AUL,
    0xC8D75180UL, 0xBFD06116UL, 0x21B4F4B5UL, 0x56B3C423UL, 0xCFBA9599UL,
    0xB8BDA50FUL, 0x2802B89EUL, 0x5F058808UL, 0xC60CD9B2UL, 0xB10BE924UL,
    0x2F6F7C87UL, 0x58684C11UL, 0xC1611DABUL, 0xB6662D3DUL, 0x76DC4190UL,
    0x01DB7106UL, 0x98D220BCUL, 0xEFD5102AUL, 0x71B18589UL, 0x06B6B51FUL,
    0x9FBFE4A5UL, 0xE8B8D433UL, 0x7807C9A2UL, 0x0F00F934UL, 0x9609A88EUL,
    0xE10E9818UL, 0x7F6A0DBBUL, 0x086D3D2DUL, 0x91646C97UL, 0xE6635C01UL,
    0x6B6B51F4UL, 0x1C6C6162UL, 0x856530D8UL, 0xF262004EUL, 0x6C0695EDUL,
    0x1B01A57BUL, 0x8208F4C1UL, 0xF50FC457UL, 0x65B0D9C6UL, 0x12B7E950UL,
    0x8BBEB8EAUL, 0xFCB9887CUL, 0x62DD1DDFUL, 0x15DA2D49UL, 0x8CD37CF3UL,
    0xFBD44C65UL, 0x4DB26158UL, 0x3AB551CEUL, 0xA3BC0074UL, 0xD4BB30E2UL,
    0x4ADFA541UL, 0x3DD895D7UL, 0xA4D1C46DUL, 0xD3D6F4FBUL, 0x4369E96AUL,
    0x346ED9FCUL, 0xAD678846UL, 0xDA60B8D0UL, 0x44042D73UL, 0x33031DE5UL,
    0xAA0A4C5FUL, 0xDD0D7CC9UL, 0x5005713CUL, 0x270241AAUL, 0xBE0B1010UL,
    0xC90C2086UL, 0x5768B525UL, 0x206F85B3UL, 0xB966D409UL, 0xCE61E49FUL,
    0x5EDEF90EUL, 0x29D9C998UL, 0xB0D09822UL, 0xC7D7A8B4UL, 0x59B33D17UL,
    0x2EB40D81UL, 0xB7BD5C3BUL, 0xC0BA6CADUL, 0xEDB88320UL, 0x9ABFB3B6UL,
    0x03B6E20CUL, 0x74B1D29AUL, 0xEAD54739UL, 0x9DD277AFUL, 0x04DB2615UL,
    0x73DC1683UL, 0xE3630B12UL, 0x94643B84UL, 0x0D6D6A3EUL, 0x7A6A5AA8UL,
    0xE40ECF0BUL, 0x9309FF9DUL, 0x0A00AE27UL, 0x7D079EB1UL, 0xF00F9344UL,
    0x8708A3D2UL, 0x1E01F268UL, 0x6906C2FEUL, 0xF762575DUL, 0x806567CBUL,
    0x196C3671UL, 0x6E6B06E7UL, 0xFED41B76UL, 0x89D32BE0UL, 0x10DA7A5AUL,
    0x67DD4ACCUL, 0xF9B9DF6FUL, 0x8EBEEFF9UL, 0x17B7BE43UL, 0x60B08ED5UL,
    0xD6D6A3E8UL, 0xA1D1937EUL, 0x38D8C2C4UL, 0x4FDFF252UL, 0xD1BB67F1UL,
    0xA6BC5767UL, 0x3FB506DDUL, 0x48B2364BUL, 0xD80D2BDAUL, 0xAF0A1B4CUL,
    0x36034AF6UL, 0x41047A60UL, 0xDF60EFC3UL, 0xA867DF55UL, 0x316E8EEFUL,
    0x4669BE79UL, 0xCB61B38CUL, 0xBC66831AUL, 0x256FD2A0UL, 0x5268E236UL,
    0xCC0C7795UL, 0xBB0B4703UL, 0x220216B9UL, 0x5505262FUL, 0xC5BA3BBEUL,
    0xB2BD0B28UL, 0x2BB45A92UL, 0x5CB36A04UL, 0xC2D7FFA7UL, 0xB5D0CF31UL,
    0x2CD99E8BUL, 0x5BDEAE1DUL, 0x9B64C2B0UL, 0xEC63F226UL, 0x756AA39CUL,
    0x026D930AUL, 0x9C0906A9UL, 0xEB0E363FUL, 0x72076785UL, 0x05005713UL,
    0x95BF4A82UL, 0xE2B87A14UL, 0x7BB12BAEUL, 0x0CB61B38UL, 0x92D28E9BUL,
    0xE5D5BE0DUL, 0x7CDCEFB7UL, 0x0BDBDF21UL, 0x86D3D2D4UL, 0xF1D4E242UL,
    0x68DDB3F8UL, 0x1FDA836EUL, 0x81BE16CDUL, 0xF6B9265BUL, 0x6FB077E1UL,
    0x18B74777UL, 0x88085AE6UL, 0xFF0F6A70UL, 0x66063BCAUL, 0x11010B5CUL,
    0x8F659EFFUL, 0xF862AE69UL, 0x616BFFD3UL, 0x166CCF45UL, 0xA00AE278UL,
    0xD70DD2EEUL, 0x4E048354UL, 0x3903B3C2UL, 0xA7672661UL, 0xD06016F7UL,
    0x4969474DUL, 0x3E6E77DBUL, 0xAED16A4AUL, 0xD9D65ADCUL, 0x40DF0B66UL,
    0x37D83BF0UL, 0xA9BCAE53UL, 0xDEBB9EC5UL, 0x47B2CF7FUL, 0x30B5FFE9UL,
    0xBDBDF21CUL, 0xCABAC28AUL, 0x53B39330UL, 0x24B4A3A6UL, 0xBAD03605UL,
    0xCDD70693UL, 0x54DE5729UL, 0x23D967BFUL, 0xB3667A2EUL, 0xC4614AB8UL,
    0x5D681B02UL, 0x2A6F2B94UL, 0xB40BBE37UL, 0xC30C8EA1UL, 0x5A05DF1BUL,
    0x2D02EF8DUL};

#endif

static unsigned long hash_rotl32(unsigned long x, unsigned int r) {
  x &= M32;
  return ((x << r) | (x >> (32U - r))) & M32;
}

static unsigned long hash_mul32(unsigned long a, unsigned long b) {
  return ((a & M32) * (b & M32)) & M32;
}

/* Keep length in native elements so there is no expanded buffer, pointer
 * subtraction or multiplication of the full length for bounds checks. */
typedef struct hash_input {
  const unsigned char *p;
  size_t left;
  unsigned int groups;
  unsigned int part;
} hash_input_t;

static void hash_init(hash_input_t *r, const void *data, size_t n,
                      unsigned int groups) {
  r->p = (const unsigned char *)data;
  r->left = n;
  r->groups = groups;
  r->part = 0;
}

/* Called with a threshold of 4 or 16. Multiply only for short tails. */
static int hash_has(const hash_input_t *r, unsigned int n) {
#if DS_NATIVE_OCTETS
  return r->left >= n;
#else
  return r->left >= n || r->left * r->groups - r->part >= n;
#endif
}

static unsigned long hash_next(hash_input_t *r) {
#if DS_NATIVE_OCTETS
  r->left--;
  return *r->p++;
#else
  unsigned long v = DS_BYTE_GROUP(*r->p, r->part);
  if (++r->part == r->groups) {
    r->p++;
    r->left--;
    r->part = 0;
  }
  return v;
#endif
}

static unsigned long hash_read32(hash_input_t *r) {
#if DS_NATIVE_OCTETS
  const unsigned char *p = r->p;
  r->p += 4;
  r->left -= 4;
  return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
         ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
#else
  unsigned long v = hash_next(r);
  v |= hash_next(r) << 8;
  v |= hash_next(r) << 16;
  return v | (hash_next(r) << 24);
#endif
}

static unsigned long hash_fnv(const void *data, size_t length,
                              unsigned int groups) {
  hash_input_t r;
  unsigned long h = 0x811C9DC5UL;
  hash_init(&r, data, length, groups);
  while (r.left != 0) {
    h = hash_mul32(h ^ hash_next(&r), 0x01000193UL);
  }
  return h;
}

unsigned long ds_hash_fnv1a32(const void *data, size_t length) {
  return hash_fnv(data, length, DS_BYTE_GROUPS);
}

unsigned long ds_hash_cstr(const char *text) {
  return ds_hash_fnv1a32(text, strlen(text));
}

unsigned long ds_hash_mix32(unsigned long h) {
  h &= M32;
  h ^= h >> 16;
  h = hash_mul32(h, 0x85EBCA6BUL);
  h ^= h >> 13;
  h = hash_mul32(h, 0xC2B2AE35UL);
  h ^= h >> 16;
  return h;
}

unsigned long ds_hash_combine32(unsigned long hash, unsigned long value) {
  hash &= M32;
  hash ^=
      (ds_hash_mix32(value) + 0x9E3779B9UL + (hash << 6) + (hash >> 2)) & M32;
  return hash & M32;
}

static unsigned long hash_murmur(const void *data, size_t length,
                                 unsigned long seed, unsigned int groups) {
  const unsigned long c1 = 0xCC9E2D51UL;
  const unsigned long c2 = 0x1B873593UL;
  unsigned long h = seed & M32;
  unsigned long k;
  hash_input_t r;
  hash_init(&r, data, length, groups);
  while (hash_has(&r, 4)) {
    k = hash_read32(&r);
    k = hash_mul32(k, c1);
    k = hash_rotl32(k, 15);
    k = hash_mul32(k, c2);
    h ^= k;
    h = hash_rotl32(h, 13);
    h = (hash_mul32(h, 5UL) + 0xE6546B64UL) & M32;
  }
  if (r.left != 0) {
    unsigned int shift = 0;
    k = 0;
    do {
      k |= hash_next(&r) << shift;
      shift += 8;
    } while (r.left != 0);
    k = hash_mul32(k, c1);
    k = hash_rotl32(k, 15);
    h ^= hash_mul32(k, c2);
  }
  h ^= ((unsigned long)length * groups) & M32;
  return ds_hash_mix32(h);
}

unsigned long ds_hash_murmur3_32(const void *data, size_t length,
                                 unsigned long seed) {
  return hash_murmur(data, length, seed, DS_BYTE_GROUPS);
}

#define XXH_P1 2654435761UL
#define XXH_P2 2246822519UL
#define XXH_P3 3266489917UL
#define XXH_P4 668265263UL
#define XXH_P5 374761393UL

static unsigned long hash_xxh_round(unsigned long v, unsigned long input) {
  v = (v + hash_mul32(input, XXH_P2)) & M32;
  v = hash_rotl32(v, 13);
  return hash_mul32(v, XXH_P1);
}

static unsigned long hash_xxh(const void *data, size_t length,
                              unsigned long seed, unsigned int groups) {
  hash_input_t r;
  unsigned long h;
  unsigned long v1;
  unsigned long v2;
  unsigned long v3;
  unsigned long v4;
  seed &= M32;
  hash_init(&r, data, length, groups);
  if (hash_has(&r, 16)) {
    v1 = (seed + XXH_P1 + XXH_P2) & M32;
    v2 = (seed + XXH_P2) & M32;
    v3 = seed;
    v4 = (seed - XXH_P1) & M32;
    while (hash_has(&r, 16)) {
      v1 = hash_xxh_round(v1, hash_read32(&r));
      v2 = hash_xxh_round(v2, hash_read32(&r));
      v3 = hash_xxh_round(v3, hash_read32(&r));
      v4 = hash_xxh_round(v4, hash_read32(&r));
    }
    h = (hash_rotl32(v1, 1) + hash_rotl32(v2, 7) + hash_rotl32(v3, 12) +
         hash_rotl32(v4, 18)) &
        M32;
  } else {
    h = (seed + XXH_P5) & M32;
  }
  h = (h + ((unsigned long)length * groups & M32)) & M32;
  while (hash_has(&r, 4)) {
    h = (h + hash_mul32(hash_read32(&r), XXH_P3)) & M32;
    h = hash_mul32(hash_rotl32(h, 17), XXH_P4);
  }
  while (r.left != 0) {
    h = (h + hash_mul32(hash_next(&r), XXH_P5)) & M32;
    h = hash_mul32(hash_rotl32(h, 11), XXH_P1);
  }
  h ^= h >> 15;
  h = hash_mul32(h, XXH_P2);
  h ^= h >> 13;
  h = hash_mul32(h, XXH_P3);
  h ^= h >> 16;
  return h;
}

unsigned long ds_hash_xxh32(const void *data, size_t length,
                            unsigned long seed) {
  return hash_xxh(data, length, seed, DS_BYTE_GROUPS);
}

static unsigned long hash_crc(unsigned long crc, const void *data,
                              size_t length, unsigned int bits) {
  const unsigned char *p = (const unsigned char *)data;
  size_t i;
  crc = (crc ^ M32) & M32;
  for (i = 0; i < length; i++) {
#if DS_NATIVE_OCTETS && !defined(DS_CRC32_SMALL)
    (void)bits;
    crc = hash_crc32_table[(crc ^ p[i]) & 255UL] ^ (crc >> 8);
#else
    unsigned long v = p[i];
    unsigned int j;
    for (j = 0; j < bits; j++) {
      crc = (crc >> 1) ^ (((crc ^ v) & 1UL) ? 0xEDB88320UL : 0UL);
      v >>= 1;
    }
#endif
  }
  return (crc ^ M32) & M32;
}

unsigned long ds_crc32(unsigned long crc, const void *data, size_t length) {
  return hash_crc(crc, data, length, CHAR_BIT);
}

static unsigned long hash_adler(unsigned long adler, const void *data,
                                size_t length, unsigned int groups) {
  hash_input_t r;
  unsigned long a = adler & 0xFFFFUL;
  unsigned long b = (adler >> 16) & 0xFFFFUL;
  hash_init(&r, data, length, groups);
  while (r.left != 0) {
    /* At most 5552 octets per reduction, even on a wide-byte target. */
    unsigned int chunk = 5552;
    do {
      a += hash_next(&r);
      b += a;
    } while (--chunk != 0 && r.left != 0);
    a %= 65521UL;
    b %= 65521UL;
  }
  return (b << 16) | a;
}

unsigned long ds_adler32(unsigned long adler, const void *data, size_t length) {
  return hash_adler(adler, data, length, DS_BYTE_GROUPS);
}

static unsigned int hash_fletcher(const void *data, size_t length,
                                  unsigned int groups) {
  hash_input_t r;
  unsigned int sum1 = 0;
  unsigned int sum2 = 0;
  hash_init(&r, data, length, groups);
  while (r.left != 0) {
    sum1 = (sum1 + (unsigned int)hash_next(&r)) % 255U;
    sum2 = (sum2 + sum1) % 255U;
  }
  return (sum2 << 8) | sum1;
}

unsigned int ds_fletcher16(const void *data, size_t length) {
  return hash_fletcher(data, length, DS_BYTE_GROUPS);
}

static ds_status_t hash_check(const unsigned char *data, size_t count,
                              const void *out) {
  if (out == NULL || (data == NULL && count != 0)) {
    return DS_ERR_NULL;
  }
  return DS_OCTETS_FIT(data, count) ? DS_OK : DS_ERR_RANGE;
}

ds_status_t ds_hash_fnv1a32_octets(const unsigned char *data, size_t count,
                                   unsigned long *out) {
  ds_status_t st = hash_check(data, count, out);
  if (st == DS_OK) {
    *out = hash_fnv(data, count, 1);
  }
  return st;
}

ds_status_t ds_hash_murmur3_32_octets(const unsigned char *data, size_t count,
                                      unsigned long seed, unsigned long *out) {
  ds_status_t st = hash_check(data, count, out);
  if (st == DS_OK) {
    *out = hash_murmur(data, count, seed, 1);
  }
  return st;
}

ds_status_t ds_hash_xxh32_octets(const unsigned char *data, size_t count,
                                 unsigned long seed, unsigned long *out) {
  ds_status_t st = hash_check(data, count, out);
  if (st == DS_OK) {
    *out = hash_xxh(data, count, seed, 1);
  }
  return st;
}

ds_status_t ds_crc32_octets(unsigned long crc, const unsigned char *data,
                            size_t count, unsigned long *out) {
  ds_status_t st = hash_check(data, count, out);
  if (st == DS_OK) {
    *out = hash_crc(crc, data, count, DS_OCTET_BITS);
  }
  return st;
}

ds_status_t ds_adler32_octets(unsigned long adler, const unsigned char *data,
                              size_t count, unsigned long *out) {
  ds_status_t st = hash_check(data, count, out);
  if (st == DS_OK) {
    *out = hash_adler(adler, data, count, 1);
  }
  return st;
}

ds_status_t ds_fletcher16_octets(const unsigned char *data, size_t count,
                                 unsigned int *out) {
  ds_status_t st = hash_check(data, count, out);
  if (st == DS_OK) {
    *out = hash_fletcher(data, count, 1);
  }
  return st;
}
