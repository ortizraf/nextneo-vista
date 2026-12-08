#pragma once
// Leitura do envelope gzip (RFC 1952), sem dependências: só a P4 pede respostas em gzip
// (services/https_fetch.cpp), mas a lógica é pura e testada no computador
// (shared/test/test_native_gzip).
#include <stddef.h>
#include <stdint.h>

struct GzipMember {
  size_t deflatePos = 0;   // início do fluxo deflate
  size_t deflateLen = 0;   // bytes do fluxo deflate (sem o trailer CRC32+ISIZE)
  uint32_t isize = 0;      // tamanho descomprimido (mod 2^32), do trailer
};

// false: não é gzip/deflate, cabeçalho truncado ou tamanho descomprimido fora de (0, maxOut].
bool gzipParse(const uint8_t *g, size_t n, GzipMember &out, size_t maxOut);
