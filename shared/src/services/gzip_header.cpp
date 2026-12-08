#include "services/gzip_header.h"
#include <initializer_list>

bool gzipParse(const uint8_t *g, size_t n, GzipMember &out, size_t maxOut) {
  if (!g || n < 18 || g[0] != 0x1f || g[1] != 0x8b || g[2] != 8) return false;
  const uint8_t flg = g[3];
  if (flg & 0xE0) return false;                                   // bits reservados
  size_t pos = 10;
  if (flg & 4) {                                                  // FEXTRA
    if (pos + 2 > n) return false;
    pos += 2 + (size_t)(g[pos] | (g[pos + 1] << 8));
  }
  for (uint8_t bit : {(uint8_t)8, (uint8_t)16}) {                 // FNAME, FCOMMENT (terminados em 0)
    if (!(flg & bit)) continue;
    while (pos < n && g[pos]) pos++;
    pos++;
  }
  if (flg & 2) pos += 2;                                          // FHCRC
  if (pos + 8 > n) return false;
  const uint32_t isize = (uint32_t)g[n - 4] | ((uint32_t)g[n - 3] << 8) | ((uint32_t)g[n - 2] << 16) |
                         ((uint32_t)g[n - 1] << 24);
  if (isize == 0 || isize > maxOut) return false;
  out.deflatePos = pos;
  out.deflateLen = n - 8 - pos;
  out.isize = isize;
  return true;
}
