#ifndef M4RK_DOC_H
#define M4RK_DOC_H

#include "buffer.h"

#include <glib.h>

typedef struct {
  gsize start;
  gsize end;
} M4Span;

#define M4_SPAN_NONE ((M4Span){G_MAXSIZE, G_MAXSIZE})

typedef enum {
  M4_RUN_EM = 1,
  M4_RUN_STRONG = 2,
  M4_RUN_CODE = 4,
  M4_RUN_LINK = 8,
} M4RunFlags;

typedef struct {
  char *text;
  guint flags;
  char *href;
  M4Span src;
} M4Run;

typedef struct {
  M4Run *runs;
  gsize nruns;
  M4Span src;
} M4RichText;

typedef struct {
  M4RichText *cells;
  gsize ncells;
  gboolean is_header;
} M4TableRow;

typedef struct {
  M4TableRow *rows;
  gsize nrows;
} M4Table;

typedef enum {
  M4_BLOCK_HEADING,
  M4_BLOCK_PARAGRAPH,
  M4_BLOCK_CODE,
  M4_BLOCK_HR,
  M4_BLOCK_LIST_ITEM,
  M4_BLOCK_TABLE,
} M4BlockKind;

typedef struct {
  M4BlockKind kind;
  int heading_level;
  gboolean list_ordered;
  int list_index;
  int list_depth;
  int quote_depth;
  M4RichText text;
  char *code;
  M4Span src;
  M4Table table;
} M4Block;

typedef struct {
  M4Buffer buffer;
  M4Block *blocks;
  gsize nblocks;
  M4Buffer **undo;
  gsize undo_len;
  gsize undo_cap;
  gboolean dirty;
} M4Document;

M4Document *m4_document_new(void);
void m4_document_free(M4Document *doc);

gboolean m4_document_load_bytes(M4Document *doc, const char *data, gsize len, GError **err);
gboolean m4_document_load_file(M4Document *doc, const char *path, GError **err);
gboolean m4_document_save_file(M4Document *doc, const char *path, GError **err);

gboolean m4_document_replace_span(M4Document *doc, M4Span span, const char *text, gsize len, GError **err);
gboolean m4_document_insert_at(M4Document *doc, gsize offset, const char *text, gsize len, GError **err);
gboolean m4_document_paste_image_file(M4Document *doc, const char *md_path, const char *image_path,
                                      GError **err);
gboolean m4_document_undo(M4Document *doc);

gboolean m4_span_expand_link(const char *bytes, gsize len, M4Span inner, M4Span *out);

const char *m4_document_bytes(const M4Document *doc);
gsize m4_document_len(const M4Document *doc);

gboolean m4_span_valid(M4Span s);

void m4_rich_text_clear(M4RichText *rt);
void m4_table_clear(M4Table *t);

#endif
