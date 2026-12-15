#include "layout.h"

#include <math.h>
#include <string.h>

static char *
rich_to_plain(const M4RichText *rt, guint *out_len)
{
  GString *s = g_string_new(NULL);
  for (gsize i = 0; i < rt->nruns; i++)
    g_string_append(s, rt->runs[i].text);
  if (out_len)
    *out_len = (guint)s->len;
  return g_string_free(s, FALSE);
}

static PangoAttrList *
rich_attrs(const M4RichText *rt, const M4Style *style)
{
  PangoAttrList *list = pango_attr_list_new();
  guint off = 0;
  M4Color link = m4_color_link();

  for (gsize i = 0; i < rt->nruns; i++) {
    const M4Run *run = &rt->runs[i];
    guint len = (guint)strlen(run->text);
    if (len == 0)
      continue;
    if (run->flags & M4_RUN_STRONG) {
      PangoAttribute *a = pango_attr_weight_new(PANGO_WEIGHT_BOLD);
      a->start_index = off;
      a->end_index = off + len;
      pango_attr_list_insert(list, a);
    }
    if (run->flags & M4_RUN_EM) {
      PangoAttribute *a = pango_attr_style_new(PANGO_STYLE_ITALIC);
      a->start_index = off;
      a->end_index = off + len;
      pango_attr_list_insert(list, a);
    }
    if (run->flags & M4_RUN_CODE) {
      PangoAttribute *f = pango_attr_font_desc_new(style->mono);
      f->start_index = off;
      f->end_index = off + len;
      pango_attr_list_insert(list, f);
    }
    if (run->flags & M4_RUN_LINK) {
      PangoAttribute *c = pango_attr_foreground_new((guint16)(link.r * 65535),
                                                    (guint16)(link.g * 65535),
                                                    (guint16)(link.b * 65535));
      c->start_index = off;
      c->end_index = off + len;
      pango_attr_list_insert(list, c);
      PangoAttribute *u = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
      u->start_index = off;
      u->end_index = off + len;
      pango_attr_list_insert(list, u);
    }
    off += len;
  }
  return list;
}

static void
text_layout_clear(M4TextLayout *tl)
{
  if (tl->layout)
    g_object_unref(tl->layout);
  tl->layout = NULL;
  tl->height = 0;
}

static void
table_layout_clear(M4TableLayout *tl)
{
  g_free(tl->col_width);
  g_free(tl->col_x);
  g_free(tl->row_height);
  g_free(tl->row_y);
  if (tl->cells) {
    for (gsize i = 0; i < tl->nrows * tl->ncols; i++) {
      if (tl->cells[i])
        g_object_unref(tl->cells[i]);
    }
  }
  g_free(tl->cells);
  memset(tl, 0, sizeof(*tl));
}

/* Longest word, and the unwrapped line. A column may shrink from the line down
   to the word; it must not shrink further, or a short column beside a long one
   is crushed to a single character when the window narrows. */
static void
measure_cell_limits(PangoContext *ctx, const M4RichText *rt, const M4Style *style,
                    PangoFontDescription *font, double *out_min, double *out_max)
{
  *out_min = 0;
  *out_max = 0;
  if (!rt || rt->nruns == 0)
    return;

  guint plen = 0;
  char *plain = rich_to_plain(rt, &plen);
  PangoAttrList *attrs = rich_attrs(rt, style);
  PangoLayout *layout = pango_layout_new(ctx);
  pango_layout_set_font_description(layout, font);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD);
  pango_layout_set_text(layout, plain, (int)plen);
  pango_layout_set_attributes(layout, attrs);

  int w = 0;
  pango_layout_get_size(layout, &w, NULL);
  *out_max = w / (double)PANGO_SCALE;

  pango_layout_set_width(layout, PANGO_SCALE);
  pango_layout_get_size(layout, &w, NULL);
  *out_min = w / (double)PANGO_SCALE + 1.0;
  if (*out_min > *out_max)
    *out_min = *out_max;

  g_object_unref(layout);
  g_free(plain);
  pango_attr_list_unref(attrs);
}

static double
layout_rich(M4TextLayout *out, PangoContext *ctx, const M4RichText *rt,
            const M4Style *style, PangoFontDescription *font, double width)
{
  text_layout_clear(out);
  if (!rt || rt->nruns == 0) {
    out->height = 0;
    return 0;
  }

  guint plen = 0;
  char *plain = rich_to_plain(rt, &plen);
  PangoAttrList *attrs = rich_attrs(rt, style);

  out->layout = pango_layout_new(ctx);
  pango_layout_set_font_description(out->layout, font);
  pango_layout_set_wrap(out->layout, PANGO_WRAP_WORD);
  pango_layout_set_spacing(out->layout, (int)((style->line_spacing - 1.0) * pango_font_description_get_size(font)));
  if (width > 0)
    pango_layout_set_width(out->layout, (int)(width * PANGO_SCALE));
  pango_layout_set_text(out->layout, plain, (int)plen);
  pango_layout_set_attributes(out->layout, attrs);

  int h = 0;
  pango_layout_get_size(out->layout, NULL, &h);
  out->height = h / (double)PANGO_SCALE;

  g_free(plain);
  pango_attr_list_unref(attrs);
  return out->height;
}

static double
block_inner_width(const M4Block *b, const M4Style *style, double viewport_width)
{
  double mx = m4_style_margin_x(style, viewport_width);
  double w = viewport_width - 2 * mx;
  w -= b->quote_depth * (style->quote_indent + style->quote_bar + 4);
  w -= b->list_depth * style->list_indent;
  return w > 40 ? w : 40;
}

static double
block_x_offset(const M4Block *b, const M4Style *style, double viewport_width)
{
  double mx = m4_style_margin_x(style, viewport_width);
  return mx + b->quote_depth * (style->quote_indent + style->quote_bar + 4) +
         b->list_depth * style->list_indent;
}

static void
layout_table(M4TableLayout *out, PangoContext *ctx, const M4Table *table,
             const M4Style *style, double inner_w)
{
  table_layout_clear(out);
  if (!table || table->nrows == 0)
    return;

  gsize ncols = 0;
  for (gsize r = 0; r < table->nrows; r++)
    if (table->rows[r].ncells > ncols)
      ncols = table->rows[r].ncells;
  if (ncols == 0)
    return;

  out->ncols = ncols;
  out->nrows = table->nrows;
  out->col_width = g_new0(double, ncols);
  out->col_x = g_new0(double, ncols);
  out->row_height = g_new0(double, out->nrows);
  out->row_y = g_new0(double, out->nrows);
  out->cells = g_new0(PangoLayout *, ncols * out->nrows);

  double pad2 = 2 * style->table_pad_x;
  double *col_min = g_new(double, ncols);
  double *col_max = g_new(double, ncols);
  double sum_min = 0;
  double sum_max = 0;
  for (gsize c = 0; c < ncols; c++) {
    double min_w = 24;
    double max_w = 24;
    for (gsize r = 0; r < table->nrows; r++) {
      if (c >= table->rows[r].ncells)
        continue;
      double cell_min = 0;
      double cell_max = 0;
      measure_cell_limits(ctx, &table->rows[r].cells[c], style, style->body, &cell_min, &cell_max);
      if (cell_min + pad2 > min_w)
        min_w = cell_min + pad2;
      if (cell_max + pad2 > max_w)
        max_w = cell_max + pad2;
    }
    if (max_w < min_w)
      max_w = min_w;
    col_min[c] = min_w;
    col_max[c] = max_w;
    sum_min += min_w;
    sum_max += max_w;
  }

  double sum = sum_min;
  if (inner_w > 0 && sum_max <= inner_w && sum_max > 0) {
    double extra = inner_w - sum_max;
    for (gsize c = 0; c < ncols; c++)
      out->col_width[c] = col_max[c] + extra * (col_max[c] / sum_max);
    sum = inner_w;
  } else if (inner_w > 0 && sum_min < inner_w && sum_max > sum_min) {
    double slack = inner_w - sum_min;
    double flex = sum_max - sum_min;
    for (gsize c = 0; c < ncols; c++)
      out->col_width[c] = col_min[c] + (col_max[c] - col_min[c]) * (slack / flex);
    sum = inner_w;
  } else {
    for (gsize c = 0; c < ncols; c++)
      out->col_width[c] = col_min[c];
    sum = sum_min;
  }
  g_free(col_min);
  g_free(col_max);
  out->width = sum;

  double x = 0;
  for (gsize c = 0; c < ncols; c++) {
    out->col_x[c] = x;
    x += out->col_width[c];
  }

  double y = 0;
  for (gsize r = 0; r < table->nrows; r++) {
    double row_h = style->table_pad_y * 2;
    for (gsize c = 0; c < ncols; c++) {
      if (c >= table->rows[r].ncells)
        continue;
      PangoLayout *cell = pango_layout_new(ctx);
      guint plen = 0;
      char *plain = rich_to_plain(&table->rows[r].cells[c], &plen);
      PangoAttrList *attrs = rich_attrs(&table->rows[r].cells[c], style);
      pango_layout_set_font_description(cell, style->body);
      pango_layout_set_wrap(cell, PANGO_WRAP_WORD_CHAR);
      double cw = out->col_width[c] - pad2;
      if (cw < 1)
        cw = 1;
      pango_layout_set_width(cell, (int)(cw * PANGO_SCALE));
      pango_layout_set_text(cell, plain, (int)plen);
      pango_layout_set_attributes(cell, attrs);
      int lh = 0;
      pango_layout_get_size(cell, NULL, &lh);
      double ch = lh / (double)PANGO_SCALE + 2 * style->table_pad_y;
      if (ch > row_h)
        row_h = ch;
      out->cells[r * ncols + c] = cell;
      g_free(plain);
      pango_attr_list_unref(attrs);
    }
    out->row_height[r] = row_h;
    out->row_y[r] = y;
    y += row_h;
  }
  if (out->nrows > 0)
    out->header_height = out->row_height[0];
  out->height = y;
}

M4Layout *
m4_layout_new(void)
{
  return g_new0(M4Layout, 1);
}

void
m4_layout_free(M4Layout *layout)
{
  if (!layout)
    return;
  for (gsize i = 0; i < layout->nblocks; i++) {
    text_layout_clear(&layout->blocks[i].text);
    table_layout_clear(&layout->blocks[i].table);
  }
  g_free(layout->blocks);
  g_free(layout);
}

static void
layout_one_block(M4BlockLayout *bl, const M4Block *b, PangoContext *ctx, const M4Style *style,
                 double viewport_width)
{
  double inner = block_inner_width(b, style, viewport_width);
  bl->x_offset = block_x_offset(b, style, viewport_width);

  switch (b->kind) {
  case M4_BLOCK_HEADING: {
    PangoFontDescription *font = m4_style_heading_font(style, b->heading_level);
    layout_rich(&bl->text, ctx, &b->text, style, font, inner);
    pango_font_description_free(font);
    bl->height = bl->text.height + style->block_gap;
    bl->width = inner;
    break;
  }
  case M4_BLOCK_PARAGRAPH:
  case M4_BLOCK_LIST_ITEM:
    layout_rich(&bl->text, ctx, &b->text, style, style->body, inner);
    bl->height = bl->text.height + style->block_gap;
    if (b->kind == M4_BLOCK_LIST_ITEM)
      bl->height += 4;
    bl->width = inner;
    break;
  case M4_BLOCK_CODE: {
    bl->text.layout = pango_layout_new(ctx);
    pango_layout_set_font_description(bl->text.layout, style->mono);
    pango_layout_set_wrap(bl->text.layout, PANGO_WRAP_WORD);
    pango_layout_set_width(bl->text.layout, (int)(inner * PANGO_SCALE));
    const char *code = b->code ? b->code : "";
    pango_layout_set_text(bl->text.layout, code, -1);
    int h = 0;
    pango_layout_get_size(bl->text.layout, NULL, &h);
    bl->text.height = h / (double)PANGO_SCALE + 2 * style->code_pad;
    bl->height = bl->text.height + style->block_gap;
    bl->width = inner;
    break;
  }
  case M4_BLOCK_HR:
    bl->height = style->hr_height + style->block_gap;
    bl->width = inner;
    break;
  case M4_BLOCK_TABLE:
    layout_table(&bl->table, ctx, &b->table, style, inner);
    bl->height = bl->table.height + style->block_gap;
    bl->width = bl->table.width;
    break;
  default:
    bl->height = style->block_gap;
    bl->width = inner;
    break;
  }
}

static void
layout_finish(M4Layout *layout, const M4Style *style, double viewport_width)
{
  double max_w = 0;
  for (gsize i = 0; i < layout->nblocks; i++) {
    M4BlockLayout *bl = &layout->blocks[i];
    if (bl->x_offset + bl->width > max_w)
      max_w = bl->x_offset + bl->width;
  }
  if (layout->nblocks > 0) {
    M4BlockLayout *last = &layout->blocks[layout->nblocks - 1];
    layout->total_height = last->y + last->height + style->margin_y;
  } else
    layout->total_height = 2 * style->margin_y;
  layout->total_width = max_w + m4_style_margin_x(style, viewport_width);
  if (layout->total_width < viewport_width)
    layout->total_width = viewport_width;
}

void
m4_layout_rebuild(M4Layout *layout, const M4Document *doc, PangoContext *ctx,
                  const M4Style *style, double viewport_width)
{
  for (gsize i = 0; i < layout->nblocks; i++) {
    text_layout_clear(&layout->blocks[i].text);
    table_layout_clear(&layout->blocks[i].table);
  }
  g_free(layout->blocks);
  layout->blocks = NULL;
  layout->nblocks = 0;

  layout->content_width = viewport_width;
  layout->blocks = g_new0(M4BlockLayout, doc->nblocks);
  layout->nblocks = doc->nblocks;

  double y = style->margin_y;
  for (gsize i = 0; i < doc->nblocks; i++) {
    M4BlockLayout *bl = &layout->blocks[i];
    layout_one_block(bl, &doc->blocks[i], ctx, style, viewport_width);
    bl->y = y;
    y += bl->height;
  }
  layout_finish(layout, style, viewport_width);
}

void
m4_layout_rebuild_from(M4Layout *layout, const M4Document *doc, PangoContext *ctx,
                       const M4Style *style, double viewport_width, gsize start_block)
{
  if (start_block == 0 || doc->nblocks != layout->nblocks) {
    m4_layout_rebuild(layout, doc, ctx, style, viewport_width);
    return;
  }

  layout->content_width = viewport_width;
  double y = layout->blocks[start_block - 1].y + layout->blocks[start_block - 1].height;

  for (gsize i = start_block; i < layout->nblocks; i++) {
    text_layout_clear(&layout->blocks[i].text);
    table_layout_clear(&layout->blocks[i].table);
    layout_one_block(&layout->blocks[i], &doc->blocks[i], ctx, style, viewport_width);
    layout->blocks[i].y = y;
    y += layout->blocks[i].height;
  }
  layout_finish(layout, style, viewport_width);
}

const M4BlockLayout *
m4_layout_block(const M4Layout *layout, gsize index)
{
  if (!layout || index >= layout->nblocks)
    return NULL;
  return &layout->blocks[index];
}
