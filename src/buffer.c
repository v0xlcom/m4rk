#include "buffer.h"

#include <string.h>

static void
ensure_gap(M4Buffer *b, gsize need)
{
  if (b->cap >= b->len + need)
    return;
  gsize new_cap = b->cap ? b->cap * 2 : 256;
  while (new_cap < b->len + need)
    new_cap *= 2;
  char *nd = g_malloc(new_cap);
  gsize pre = b->gap_start;
  gsize post = b->len - b->gap_start;
  if (b->data) {
    memcpy(nd, b->data, pre);
    memcpy(nd + pre + b->gap_len, b->data + pre, post);
    g_free(b->data);
  }
  b->data = nd;
  b->cap = new_cap;
}

static void
gap_to_end(M4Buffer *b)
{
  if (b->gap_len == 0)
    return;
  gsize post = b->len - b->gap_start;
  if (post > 0)
    memmove(b->data + b->gap_start + b->gap_len, b->data + b->gap_start, post);
  b->gap_start = b->len;
}

void
m4_buffer_init(M4Buffer *b)
{
  memset(b, 0, sizeof(*b));
}

void
m4_buffer_free(M4Buffer *b)
{
  g_free(b->data);
  memset(b, 0, sizeof(*b));
}

void
m4_buffer_set(M4Buffer *b, const char *data, gsize len)
{
  m4_buffer_free(b);
  b->data = g_malloc(len + 1);
  memcpy(b->data, data, len);
  b->data[len] = '\0';
  b->len = len;
  b->cap = len + 1;
  b->gap_start = len;
  b->gap_len = 0;
}

void
m4_buffer_flatten(M4Buffer *b)
{
  gap_to_end(b);
}

const char *
m4_buffer_bytes(const M4Buffer *b)
{
  return b->data ? b->data : "";
}

gsize
m4_buffer_len(const M4Buffer *b)
{
  return b->len;
}

gboolean
m4_buffer_replace(M4Buffer *b, gsize start, gsize end, const char *insert, gsize insert_len)
{
  m4_buffer_flatten(b);
  if (start > end || end > b->len)
    return FALSE;
  b->gap_start = start;
  b->gap_len = end - start;
  gsize delta = insert_len - b->gap_len;
  ensure_gap(b, delta > 0 ? delta : 0);
  if (insert_len > 0)
    memcpy(b->data + b->gap_start, insert, insert_len);
  b->gap_start += insert_len;
  b->gap_len = 0;
  b->len += delta;
  if (b->data)
    b->data[b->len] = '\0';
  return TRUE;
}

M4Buffer *
m4_buffer_clone(const M4Buffer *b)
{
  M4Buffer *c = g_new0(M4Buffer, 1);
  m4_buffer_set(c, m4_buffer_bytes(b), m4_buffer_len(b));
  return c;
}
