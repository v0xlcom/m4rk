#include "doc.h"

#include "../vendor/md4c.h"

#include <gio/gio.h>
#include <string.h>

#define MD_FLAGS (MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS)

typedef struct {
  M4Document *doc;
  M4Block *cur_block;
  M4RichText *cur_text;
  guint span_stack[32];
  int span_depth;
  int quote_depth;
  int list_depth;
  gboolean list_ordered[16];
  int ol_counter[16];
  gboolean in_thead;
  M4Table *building_table;
  M4TableRow *cur_row;
  M4RichText *cur_cell;
  GString *code_buf;
  char *href_stack[32];
} ParseCtx;

static void
span_touch(M4Span *sp, ParseCtx *ctx, const MD_CHAR *text, MD_SIZE size)
{
  if (!sp || !ctx->doc || size == 0)
    return;
  const char *base = m4_buffer_bytes(&ctx->doc->buffer);
  if (!base || text < base)
    return;
  gsize off = (gsize)(text - base);
  gsize end = off + size;
  if (!m4_span_valid(*sp)) {
    sp->start = off;
    sp->end = end;
    return;
  }
  if (off < sp->start)
    sp->start = off;
  if (end > sp->end)
    sp->end = end;
}

static void
runs_push(ParseCtx *ctx, const char *text, MD_SIZE size, guint flags, const char *href)
{
  if (!ctx->cur_text || size == 0)
    return;

  guint combined = flags;
  const char *link = href;
  for (int i = 0; i < ctx->span_depth; i++) {
    combined |= ctx->span_stack[i];
    if ((ctx->span_stack[i] & M4_RUN_LINK) && ctx->href_stack[i])
      link = ctx->href_stack[i];
  }

  M4RichText *rt = ctx->cur_text;
  rt->runs = g_realloc(rt->runs, (rt->nruns + 1) * sizeof(M4Run));
  M4Run *run = &rt->runs[rt->nruns++];
  run->text = g_strndup(text, size);
  run->flags = combined;
  run->href = (combined & M4_RUN_LINK) && link ? g_strdup(link) : NULL;
  run->src = M4_SPAN_NONE;
  if (ctx->doc && size > 0) {
    const char *base = m4_buffer_bytes(&ctx->doc->buffer);
    if (base && text >= base) {
      gsize off = (gsize)(text - base);
      run->src.start = off;
      run->src.end = off + size;
    }
  }
}

static M4Block *
block_start(ParseCtx *ctx, M4BlockKind kind)
{
  M4Document *doc = ctx->doc;
  doc->blocks = g_realloc(doc->blocks, (doc->nblocks + 1) * sizeof(M4Block));
  M4Block *b = &doc->blocks[doc->nblocks++];
  memset(b, 0, sizeof(*b));
  b->kind = kind;
  b->quote_depth = ctx->quote_depth;
  b->list_depth = ctx->list_depth;
  b->text.src = M4_SPAN_NONE;
  b->src = M4_SPAN_NONE;
  ctx->cur_block = b;
  ctx->cur_text = &b->text;
  return b;
}

static int
md_enter_block(MD_BLOCKTYPE type, void *detail, void *userdata)
{
  ParseCtx *ctx = userdata;

  switch (type) {
  case MD_BLOCK_QUOTE:
    ctx->quote_depth++;
    break;
  case MD_BLOCK_UL:
    ctx->list_depth++;
    if (ctx->list_depth < 16)
      ctx->list_ordered[ctx->list_depth] = FALSE;
    break;
  case MD_BLOCK_OL: {
    MD_BLOCK_OL_DETAIL *d = detail;
    ctx->list_depth++;
    if (ctx->list_depth < 16) {
      ctx->list_ordered[ctx->list_depth] = TRUE;
      ctx->ol_counter[ctx->list_depth] = d->start;
    }
    break;
  }
  case MD_BLOCK_LI: {
    M4Block *b = block_start(ctx, M4_BLOCK_LIST_ITEM);
    b->list_ordered =
      ctx->list_depth > 0 && ctx->list_depth < 16 && ctx->list_ordered[ctx->list_depth];
    if (b->list_ordered && ctx->list_depth < 16) {
      b->list_index = ctx->ol_counter[ctx->list_depth]++;
    }
    break;
  }
  case MD_BLOCK_HR:
    block_start(ctx, M4_BLOCK_HR);
    ctx->cur_text = NULL;
    break;
  case MD_BLOCK_H: {
    MD_BLOCK_H_DETAIL *d = detail;
    M4Block *b = block_start(ctx, M4_BLOCK_HEADING);
    b->heading_level = d->level;
    break;
  }
  case MD_BLOCK_CODE: {
    M4Block *b = block_start(ctx, M4_BLOCK_CODE);
    ctx->cur_text = NULL;
    ctx->cur_block = b;
    ctx->code_buf = g_string_new(NULL);
    break;
  }
  case MD_BLOCK_P:
    if (ctx->building_table)
      break;
    if (ctx->cur_block && ctx->cur_block->kind == M4_BLOCK_LIST_ITEM)
      break;
    block_start(ctx, M4_BLOCK_PARAGRAPH);
    break;
  case MD_BLOCK_TABLE:
    ctx->building_table = g_new0(M4Table, 1);
    break;
  case MD_BLOCK_THEAD:
    ctx->in_thead = TRUE;
    break;
  case MD_BLOCK_TR:
    if (ctx->building_table) {
      M4Table *t = ctx->building_table;
      t->rows = g_realloc(t->rows, (t->nrows + 1) * sizeof(M4TableRow));
      ctx->cur_row = &t->rows[t->nrows++];
      memset(ctx->cur_row, 0, sizeof(*ctx->cur_row));
      ctx->cur_row->is_header = ctx->in_thead;
    }
    break;
  case MD_BLOCK_TH:
    if (ctx->cur_row)
      ctx->cur_row->is_header = TRUE;
    if (ctx->cur_row) {
      M4TableRow *row = ctx->cur_row;
      row->cells = g_realloc(row->cells, (row->ncells + 1) * sizeof(M4RichText));
      ctx->cur_cell = &row->cells[row->ncells++];
      memset(ctx->cur_cell, 0, sizeof(*ctx->cur_cell));
      ctx->cur_cell->src = M4_SPAN_NONE;
      ctx->cur_text = ctx->cur_cell;
    }
    break;
  case MD_BLOCK_TD:
    if (ctx->cur_row) {
      M4TableRow *row = ctx->cur_row;
      row->cells = g_realloc(row->cells, (row->ncells + 1) * sizeof(M4RichText));
      ctx->cur_cell = &row->cells[row->ncells++];
      memset(ctx->cur_cell, 0, sizeof(*ctx->cur_cell));
      ctx->cur_cell->src = M4_SPAN_NONE;
      ctx->cur_text = ctx->cur_cell;
    }
    break;
  default:
    break;
  }
  return 0;
}

static int
md_leave_block(MD_BLOCKTYPE type, void *detail, void *userdata)
{
  ParseCtx *ctx = userdata;

  switch (type) {
  case MD_BLOCK_CODE:
    if (ctx->code_buf) {
      if (ctx->cur_block && ctx->cur_block->kind == M4_BLOCK_CODE)
        ctx->cur_block->code = g_string_free(ctx->code_buf, FALSE);
      else
        g_string_free(ctx->code_buf, TRUE);
      ctx->code_buf = NULL;
    }
    break;
  case MD_BLOCK_QUOTE:
    ctx->quote_depth--;
    break;
  case MD_BLOCK_UL:
  case MD_BLOCK_OL:
    ctx->list_depth--;
    break;
  case MD_BLOCK_TABLE: {
    M4Block *b = block_start(ctx, M4_BLOCK_TABLE);
    b->table = *ctx->building_table;
    g_free(ctx->building_table);
    ctx->building_table = NULL;
    ctx->cur_text = NULL;
    break;
  }
  case MD_BLOCK_THEAD:
    ctx->in_thead = FALSE;
    break;
  case MD_BLOCK_TR:
    ctx->cur_row = NULL;
    break;
  case MD_BLOCK_TH:
  case MD_BLOCK_TD:
    ctx->cur_cell = NULL;
    ctx->cur_text = NULL;
    break;
  default:
    break;
  }
  return 0;
}

static int
md_enter_span(MD_SPANTYPE type, void *detail, void *userdata)
{
  ParseCtx *ctx = userdata;
  if (ctx->span_depth >= 32)
    return 0;

  guint flag = 0;
  const char *href = NULL;
  switch (type) {
  case MD_SPAN_EM:
    flag = M4_RUN_EM;
    break;
  case MD_SPAN_STRONG:
    flag = M4_RUN_STRONG;
    break;
  case MD_SPAN_CODE:
    flag = M4_RUN_CODE;
    break;
  case MD_SPAN_A: {
    MD_SPAN_A_DETAIL *d = detail;
    flag = M4_RUN_LINK;
    href = d->href.text;
    break;
  }
  default:
    break;
  }

  if (flag) {
    ctx->span_stack[ctx->span_depth] = flag;
    ctx->href_stack[ctx->span_depth] = (flag == M4_RUN_LINK && href) ? g_strdup(href) : NULL;
    ctx->span_depth++;
  }
  return 0;
}

static int
md_leave_span(MD_SPANTYPE type, void *detail, void *userdata)
{
  ParseCtx *ctx = userdata;
  if (ctx->span_depth > 0) {
    ctx->span_depth--;
    g_free(ctx->href_stack[ctx->span_depth]);
    ctx->href_stack[ctx->span_depth] = NULL;
  }
  return 0;
}

static int
md_text(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *userdata)
{
  ParseCtx *ctx = userdata;

  if (ctx->code_buf) {
    if (ctx->cur_block)
      span_touch(&ctx->cur_block->src, ctx, text, size);
    g_string_append_len(ctx->code_buf, text, size);
    return 0;
  }

  if (ctx->cur_text)
    span_touch(&ctx->cur_text->src, ctx, text, size);

  if (type == MD_TEXT_NORMAL || type == MD_TEXT_CODE) {
    guint extra = (type == MD_TEXT_CODE) ? M4_RUN_CODE : 0;
    runs_push(ctx, text, size, extra, NULL);
  } else if (type == MD_TEXT_BR) {
    runs_push(ctx, "\n", 1, 0, NULL);
  } else if (type == MD_TEXT_SOFTBR) {
    runs_push(ctx, " ", 1, 0, NULL);
  }
  return 0;
}

void
m4_rich_text_clear(M4RichText *rt)
{
  if (!rt)
    return;
  for (gsize i = 0; i < rt->nruns; i++) {
    g_free(rt->runs[i].text);
    g_free(rt->runs[i].href);
  }
  g_free(rt->runs);
  rt->runs = NULL;
  rt->nruns = 0;
}

void
m4_table_clear(M4Table *t)
{
  if (!t)
    return;
  for (gsize r = 0; r < t->nrows; r++) {
    for (gsize c = 0; c < t->rows[r].ncells; c++)
      m4_rich_text_clear(&t->rows[r].cells[c]);
    g_free(t->rows[r].cells);
  }
  g_free(t->rows);
  t->rows = NULL;
  t->nrows = 0;
}

M4Document *
m4_document_new(void)
{
  return g_new0(M4Document, 1);
}

gboolean
m4_span_valid(M4Span s)
{
  return s.start != G_MAXSIZE && s.end > s.start;
}

static void
doc_clear_blocks(M4Document *doc)
{
  for (gsize i = 0; i < doc->nblocks; i++) {
    M4Block *b = &doc->blocks[i];
    m4_rich_text_clear(&b->text);
    g_free(b->code);
    if (b->kind == M4_BLOCK_TABLE)
      m4_table_clear(&b->table);
  }
  g_free(doc->blocks);
  doc->blocks = NULL;
  doc->nblocks = 0;
}

static gboolean
doc_reparse(M4Document *doc, GError **err)
{
  doc_clear_blocks(doc);
  m4_buffer_flatten(&doc->buffer);
  const char *bytes = m4_buffer_bytes(&doc->buffer);
  gsize len = m4_buffer_len(&doc->buffer);

  MD_PARSER parser = {
    .enter_block = md_enter_block,
    .leave_block = md_leave_block,
    .enter_span = md_enter_span,
    .leave_span = md_leave_span,
    .text = md_text,
    .flags = MD_FLAGS,
  };

  ParseCtx ctx = {0};
  ctx.doc = doc;

  int rc = md_parse(bytes, (MD_SIZE)len, &parser, &ctx);
  if (rc != 0) {
    g_set_error(err, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Markdown parse failed (%d)", rc);
    return FALSE;
  }
  return TRUE;
}

static void
doc_undo_push(M4Document *doc)
{
  if (doc->undo_len >= 100) {
    m4_buffer_free(doc->undo[0]);
    memmove(&doc->undo[0], &doc->undo[1], (doc->undo_len - 1) * sizeof(M4Buffer *));
    doc->undo_len--;
  }
  doc->undo = g_realloc(doc->undo, (doc->undo_len + 1) * sizeof(M4Buffer *));
  doc->undo[doc->undo_len++] = m4_buffer_clone(&doc->buffer);
}

void
m4_document_free(M4Document *doc)
{
  if (!doc)
    return;
  doc_clear_blocks(doc);
  m4_buffer_free(&doc->buffer);
  for (gsize i = 0; i < doc->undo_len; i++) {
    m4_buffer_free(doc->undo[i]);
    g_free(doc->undo[i]);
  }
  g_free(doc->undo);
  g_free(doc);
}

gboolean
m4_document_load_bytes(M4Document *doc, const char *data, gsize len, GError **err)
{
  for (gsize i = 0; i < doc->undo_len; i++) {
    m4_buffer_free(doc->undo[i]);
    g_free(doc->undo[i]);
  }
  g_free(doc->undo);
  doc->undo = NULL;
  doc->undo_len = 0;

  m4_buffer_set(&doc->buffer, data, len);
  doc->dirty = FALSE;
  return doc_reparse(doc, err);
}

gboolean
m4_span_expand_link(const char *bytes, gsize len, M4Span inner, M4Span *out)
{
  if (!m4_span_valid(inner) || inner.start == 0 || bytes[inner.start - 1] != '[')
    return FALSE;
  gsize p = inner.end;
  while (p + 1 < len) {
    if (bytes[p] == ']' && bytes[p + 1] == '(') {
      gsize q = p + 2;
      while (q < len && bytes[q] != ')')
        q++;
      if (q < len) {
        out->start = inner.start - 1;
        out->end = q + 1;
        return TRUE;
      }
      break;
    }
    p++;
    if (p > inner.end + 2048)
      break;
  }
  return FALSE;
}

gboolean
m4_document_insert_at(M4Document *doc, gsize offset, const char *text, gsize len, GError **err)
{
  if (offset > m4_buffer_len(&doc->buffer))
    return FALSE;
  doc_undo_push(doc);
  if (!m4_buffer_replace(&doc->buffer, offset, offset, text, len)) {
    if (doc->undo_len > 0) {
      m4_buffer_free(doc->undo[doc->undo_len - 1]);
      g_free(doc->undo[doc->undo_len - 1]);
      doc->undo_len--;
    }
    g_set_error(err, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Insert failed");
    return FALSE;
  }
  doc->dirty = TRUE;
  return doc_reparse(doc, err);
}

gboolean
m4_document_paste_image_file(M4Document *doc, const char *md_path, const char *image_path,
                             GError **err)
{
  if (!md_path || !image_path)
    return FALSE;
  char *dir = g_path_get_dirname(md_path);
  char *base = g_path_get_basename(image_path);
  if (!g_file_test(image_path, G_FILE_TEST_EXISTS)) {
    g_set_error(err, G_FILE_ERROR, G_FILE_ERROR_NOENT, "Image not found");
    g_free(dir);
    g_free(base);
    return FALSE;
  }
  char *dest = g_build_filename(dir, base, NULL);
  for (int n = 1; g_file_test(dest, G_FILE_TEST_EXISTS) && n < 1000; n++) {
    g_free(dest);
    char *alt = g_strdup_printf("%s-%d", base, n);
    dest = g_build_filename(dir, alt, NULL);
    g_free(alt);
  }
  if (!g_file_copy(g_file_new_for_path(image_path), g_file_new_for_path(dest), G_FILE_COPY_NONE,
                   NULL, NULL, NULL, err)) {
    g_free(dir);
    g_free(base);
    g_free(dest);
    return FALSE;
  }
  char *rel = g_strdup(base);
  char *line = g_strdup_printf("\n\n![%s](%s)\n", base, rel);
  gsize at = m4_buffer_len(&doc->buffer);
  gboolean ok = m4_document_insert_at(doc, at, line, strlen(line), err);
  g_free(line);
  g_free(rel);
  g_free(dest);
  g_free(base);
  g_free(dir);
  return ok;
}

gboolean
m4_document_replace_span(M4Document *doc, M4Span span, const char *text, gsize len, GError **err)
{
  if (!m4_span_valid(span))
    return FALSE;
  doc_undo_push(doc);
  if (!m4_buffer_replace(&doc->buffer, span.start, span.end, text, len)) {
    if (doc->undo_len > 0) {
      m4_buffer_free(doc->undo[doc->undo_len - 1]);
      g_free(doc->undo[doc->undo_len - 1]);
      doc->undo_len--;
    }
    g_set_error(err, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Invalid span");
    return FALSE;
  }
  doc->dirty = TRUE;
  return doc_reparse(doc, err);
}

gboolean
m4_document_undo(M4Document *doc)
{
  if (doc->undo_len == 0)
    return FALSE;
  M4Buffer *snap = doc->undo[doc->undo_len - 1];
  doc->undo_len--;
  m4_buffer_free(&doc->buffer);
  doc->buffer = *snap;
  g_free(snap);
  doc->dirty = TRUE;
  GError *err = NULL;
  if (!doc_reparse(doc, &err)) {
    g_clear_error(&err);
    return FALSE;
  }
  return TRUE;
}

const char *
m4_document_bytes(const M4Document *doc)
{
  return m4_buffer_bytes(&doc->buffer);
}

gsize
m4_document_len(const M4Document *doc)
{
  return m4_buffer_len(&doc->buffer);
}

gboolean
m4_document_save_file(M4Document *doc, const char *path, GError **err)
{
  m4_buffer_flatten(&doc->buffer);
  if (!g_file_set_contents(path, m4_buffer_bytes(&doc->buffer), (gssize)m4_buffer_len(&doc->buffer), err))
    return FALSE;
  doc->dirty = FALSE;
  return TRUE;
}

gboolean
m4_document_load_file(M4Document *doc, const char *path, GError **err)
{
  gchar *contents = NULL;
  gsize len = 0;
  if (!g_file_get_contents(path, &contents, &len, err))
    return FALSE;
  gboolean ok = m4_document_load_bytes(doc, contents, len, err);
  g_free(contents);
  return ok;
}
