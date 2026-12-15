#ifndef M4RK_BUFFER_H
#define M4RK_BUFFER_H

#include <glib.h>

typedef struct {
  char *data;
  gsize len;
  gsize cap;
  gsize gap_start;
  gsize gap_len;
} M4Buffer;

void m4_buffer_init(M4Buffer *b);
void m4_buffer_free(M4Buffer *b);
void m4_buffer_set(M4Buffer *b, const char *data, gsize len);

void m4_buffer_flatten(M4Buffer *b);
const char *m4_buffer_bytes(const M4Buffer *b);
gsize m4_buffer_len(const M4Buffer *b);

gboolean m4_buffer_replace(M4Buffer *b, gsize start, gsize end, const char *insert, gsize insert_len);

M4Buffer *m4_buffer_clone(const M4Buffer *b);

#endif
