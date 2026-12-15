#include "view.h"

#include <math.h>
#include <string.h>

static void
m4_color_to_gdk(const M4Color *c, GdkRGBA *out)
{
  out->red = c->r;
  out->green = c->g;
  out->blue = c->b;
  out->alpha = c->a;
}

typedef struct {
  gboolean valid;
  gsize block_index;
  gboolean table;
  gsize table_row;
  gsize table_col;
  int index;
} M4TextCaret;

struct _M4rkView {
  GtkWidget parent_instance;
  M4Document *doc;
  M4Layout *layout;
  M4Style style;
  int last_layout_width;
  guint after_alloc_idle;
  GtkWidget *overlay;
  GtkWidget *editor;
  M4EditHit edit;
  gboolean edit_mode_enabled;
  gboolean editing;
  gboolean edit_opening;
  char *file_path;
  gboolean sel_active;
  gboolean sel_dragging;
  GtkWidget *context_menu;
  GSimpleAction *copy_action;
  GSimpleAction *select_all_action;
  double sel_drag_x;
  double sel_drag_y;
  M4TextCaret sel_start;
  M4TextCaret sel_end;
};

enum {
  SIGNAL_CHANGED,
  N_SIGNALS,
};

static guint m4rk_view_signals[N_SIGNALS];

G_DEFINE_TYPE(M4rkView, m4rk_view, GTK_TYPE_WIDGET)

static void
m4rk_view_emit_changed(M4rkView *self)
{
  g_signal_emit_by_name(self, "changed");
}

static GtkScrolledWindow *
view_scrolled_window(M4rkView *self)
{
  GtkWidget *vp = gtk_widget_get_ancestor(GTK_WIDGET(self), GTK_TYPE_VIEWPORT);
  if (!vp)
    return NULL;
  GtkWidget *sw = gtk_widget_get_parent(vp);
  if (!sw || !GTK_IS_SCROLLED_WINDOW(sw))
    return NULL;
  return GTK_SCROLLED_WINDOW(sw);
}

static double
view_scroll_y(M4rkView *self)
{
  GtkScrolledWindow *sw = view_scrolled_window(self);
  if (!sw)
    return 0;
  return gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(sw));
}

static double
view_scroll_x(M4rkView *self)
{
  GtkScrolledWindow *sw = view_scrolled_window(self);
  if (!sw)
    return 0;
  return gtk_adjustment_get_value(gtk_scrolled_window_get_hadjustment(sw));
}

static int
view_viewport_width(GtkWidget *widget)
{
  GtkWidget *vp = gtk_widget_get_ancestor(widget, GTK_TYPE_VIEWPORT);
  if (vp) {
    int w = gtk_widget_get_width(vp);
    if (w > 0)
      return w;
  }
  int w = gtk_widget_get_width(widget);
  return w > 0 ? w : 0;
}

/* Paragraphs track the visible width. A table that cannot shrink below its
   longest words makes the widget wider than the viewport so it can scroll,
   and that allocated width must not become the wrap width. */
static int
layout_width_px(M4rkView *self, int offered)
{
  int vp = view_viewport_width(GTK_WIDGET(self));
  if (vp > 0)
    return vp;
  if (offered > 0)
    return offered;
  if (self->last_layout_width > 0)
    return self->last_layout_width;
  return 800;
}

static void
m4rk_view_layout_for_width(M4rkView *self, int width)
{
  if (!self->doc || !self->layout || width <= 0)
    return;
  if (width == self->last_layout_width)
    return;

  self->last_layout_width = width;
  PangoContext *ctx = gtk_widget_get_pango_context(GTK_WIDGET(self));
  m4_layout_rebuild(self->layout, self->doc, ctx, &self->style, (double)width);
}

static void
m4rk_view_clear_selection(M4rkView *self)
{
  self->sel_active = FALSE;
  self->sel_start.valid = FALSE;
  self->sel_end.valid = FALSE;
}

static int
caret_cmp(const M4TextCaret *a, const M4TextCaret *b)
{
  if (!a->valid && !b->valid)
    return 0;
  if (!a->valid)
    return -1;
  if (!b->valid)
    return 1;
  if (a->block_index != b->block_index)
    return a->block_index < b->block_index ? -1 : 1;
  if (a->table != b->table)
    return a->table ? 1 : -1;
  if (a->table) {
    if (a->table_row != b->table_row)
      return a->table_row < b->table_row ? -1 : 1;
    if (a->table_col != b->table_col)
      return a->table_col < b->table_col ? -1 : 1;
  }
  if (a->index != b->index)
    return a->index < b->index ? -1 : 1;
  return 0;
}

static char *
rich_plain_dup(const M4RichText *rt)
{
  GString *s = g_string_new(NULL);
  if (rt) {
    for (gsize i = 0; i < rt->nruns; i++) {
      if (rt->runs[i].text)
        g_string_append(s, rt->runs[i].text);
    }
  }
  return g_string_free(s, FALSE);
}

static int
layout_text_len(PangoLayout *layout)
{
  if (!layout)
    return 0;
  const char *t = pango_layout_get_text(layout);
  return t ? (int)strlen(t) : 0;
}

static int
utf8_index_after_cluster(const char *text, int index, int trailing)
{
  if (!text || index < 0)
    return 0;
  int len = (int)strlen(text);
  if (index > len)
    index = len;
  if (trailing <= 0 || index >= len)
    return index;

  const char *p = text + index;
  const char *end = text + len;
  for (int i = 0; i < trailing && p < end; i++)
    p = g_utf8_next_char(p);
  if (p > end)
    p = end;
  return (int)(p - text);
}

static gboolean
caret_from_layout_coords(PangoLayout *layout, double x, double y, double tx, double ty, double pad_x,
                         double pad_y, M4TextCaret *out, gsize block_index, gboolean table,
                         gsize table_row, gsize table_col)
{
  if (!layout)
    return FALSE;

  int lx = (int)((x - tx - pad_x) * PANGO_SCALE);
  int ly = (int)((y - ty - pad_y) * PANGO_SCALE);

  /* Outside the ink (short lines, the gap under a block) Pango still returns
     the nearest cluster and FALSE. A drag must keep that cluster, or the
     selection freezes and then jumps ahead by a line. */
  int index = 0;
  int trailing = 0;
  pango_layout_xy_to_index(layout, lx, ly, &index, &trailing);

  out->valid = TRUE;
  out->block_index = block_index;
  out->table = table;
  out->table_row = table_row;
  out->table_col = table_col;
  out->index = utf8_index_after_cluster(pango_layout_get_text(layout), index, trailing);
  return TRUE;
}

static int
table_cell_cmp(gsize r, gsize c, gsize r2, gsize c2)
{
  if (r != r2)
    return r < r2 ? -1 : 1;
  if (c != c2)
    return c < c2 ? -1 : 1;
  return 0;
}

static gboolean
block_takes_caret(const M4Block *b, const M4BlockLayout *bl)
{
  switch (b->kind) {
  case M4_BLOCK_HEADING:
  case M4_BLOCK_PARAGRAPH:
  case M4_BLOCK_LIST_ITEM:
  case M4_BLOCK_CODE:
    return TRUE;
  case M4_BLOCK_TABLE:
    return bl->table.nrows > 0 && bl->table.ncols > 0;
  default:
    return FALSE;
  }
}

static void
caret_set_empty(M4TextCaret *out, gsize block_index, gboolean table, gsize row, gsize col)
{
  out->valid = TRUE;
  out->block_index = block_index;
  out->table = table;
  out->table_row = row;
  out->table_col = col;
  out->index = 0;
}

static gboolean
caret_in_block(M4rkView *view, gsize i, double x, double y, double scroll_x, M4TextCaret *out)
{
  M4Block *b = &view->doc->blocks[i];
  const M4BlockLayout *bl = &view->layout->blocks[i];

  if (b->kind == M4_BLOCK_TABLE) {
    const M4TableLayout *tl = &bl->table;
    double tx = bl->x_offset - scroll_x;
    double ty = bl->y;
    double ry = y - ty;
    gsize row = 0;
    double row_dist = G_MAXDOUBLE;
    for (gsize r = 0; r < tl->nrows; r++) {
      if (ry >= tl->row_y[r] && ry < tl->row_y[r] + tl->row_height[r]) {
        row = r;
        break;
      }
      double mid = tl->row_y[r] + tl->row_height[r] * 0.5;
      double d = fabs(ry - mid);
      if (d < row_dist) {
        row_dist = d;
        row = r;
      }
    }

    double cx = x - tx;
    gsize col = 0;
    double col_dist = G_MAXDOUBLE;
    for (gsize c = 0; c < tl->ncols; c++) {
      if (cx >= tl->col_x[c] && cx < tl->col_x[c] + tl->col_width[c]) {
        col = c;
        break;
      }
      double mid = tl->col_x[c] + tl->col_width[c] * 0.5;
      double d = fabs(cx - mid);
      if (d < col_dist) {
        col_dist = d;
        col = c;
      }
    }
    if (row >= b->table.nrows)
      return FALSE;
    if (col >= b->table.rows[row].ncells) {
      if (b->table.rows[row].ncells == 0)
        return FALSE;
      col = b->table.rows[row].ncells - 1;
    }
    if (!tl->cells)
      return FALSE;
    PangoLayout *cell = tl->cells[row * tl->ncols + col];
    if (!cell) {
      caret_set_empty(out, i, TRUE, row, col);
      return TRUE;
    }
    return caret_from_layout_coords(cell, x, y, tx + tl->col_x[col], ty + tl->row_y[row],
                                    view->style.table_pad_x, view->style.table_pad_y, out, i, TRUE, row,
                                    col);
  }

  double tx = bl->x_offset - scroll_x;
  if (b->kind == M4_BLOCK_CODE) {
    if (!bl->text.layout) {
      caret_set_empty(out, i, FALSE, 0, 0);
      return TRUE;
    }
    return caret_from_layout_coords(bl->text.layout, x, y, tx, bl->y, view->style.code_pad,
                                    view->style.code_pad, out, i, FALSE, 0, 0);
  }

  if (!bl->text.layout) {
    caret_set_empty(out, i, FALSE, 0, 0);
    return TRUE;
  }
  return caret_from_layout_coords(bl->text.layout, x, y, tx, bl->y, 0, 0, out, i, FALSE, 0, 0);
}

static gboolean
caret_at_point(M4rkView *view, double x, double y, M4TextCaret *out)
{
  memset(out, 0, sizeof(*out));
  if (!view->doc || !view->layout)
    return FALSE;

  double scroll_x = view_scroll_x(view);
  gsize nearest = 0;
  double nearest_dist = G_MAXDOUBLE;
  gboolean have_nearest = FALSE;

  for (gsize i = 0; i < view->doc->nblocks; i++) {
    M4Block *b = &view->doc->blocks[i];
    const M4BlockLayout *bl = &view->layout->blocks[i];
    if (!block_takes_caret(b, bl))
      continue;

    double top = bl->y;
    double bot = bl->y + bl->height;
    if (y >= top && y < bot)
      return caret_in_block(view, i, x, y, scroll_x, out);

    double d = y < top ? top - y : y - bot;
    if (!have_nearest || d < nearest_dist) {
      nearest_dist = d;
      nearest = i;
      have_nearest = TRUE;
    }
  }

  if (!have_nearest)
    return FALSE;

  /* Rules and the margins are not text. Pin the drag to the nearest block
     so the selection does not freeze there and skip the following lines. */
  const M4BlockLayout *bl = &view->layout->blocks[nearest];
  double cy = y;
  if (cy < bl->y)
    cy = bl->y;
  else if (cy >= bl->y + bl->height)
    cy = bl->y + bl->height - 1.0;
  return caret_in_block(view, nearest, x, cy, scroll_x, out);
}

static void
paint_layout_selection(GtkSnapshot *snap, PangoLayout *layout, double ox, double oy, int start, int end)
{
  if (!layout || start == end)
    return;
  if (start > end) {
    int t = start;
    start = end;
    end = t;
  }

  int len = layout_text_len(layout);
  if (start < 0)
    start = 0;
  if (end > len)
    end = len;
  if (start >= end)
    return;

  GdkRGBA sel;
  if (m4rk_theme_is_dark())
    gdk_rgba_parse(&sel, "rgba(25, 156, 168, 0.40)");
  else
    gdk_rgba_parse(&sel, "rgba(25, 156, 168, 0.30)");

  PangoLayoutIter *iter = pango_layout_get_iter(layout);
  if (!iter)
    return;
  do {
    PangoLayoutLine *line = pango_layout_iter_get_line_readonly(iter);
    int line_start = pango_layout_line_get_start_index(line);
    int line_end = line_start + pango_layout_line_get_length(line);
    int s = start > line_start ? start : line_start;
    int e = end < line_end ? end : line_end;
    if (s >= e)
      continue;

    /* index_to_pos() at a wrapped line's end is the start of the next line,
       so a width taken from those two points collapses and the line vanishes. */
    int *ranges = NULL;
    int n_ranges = 0;
    pango_layout_line_get_x_ranges(line, s, e, &ranges, &n_ranges);
    int y0 = 0;
    int y1 = 0;
    pango_layout_iter_get_line_yrange(iter, &y0, &y1);
    float ry = oy + (float)y0 / (float)PANGO_SCALE;
    float rh = (float)(y1 - y0) / (float)PANGO_SCALE;
    if (rh < 1.f)
      rh = 1.f;
    for (int i = 0; i < n_ranges; i++) {
      int x0 = ranges[2 * i];
      int x1 = ranges[2 * i + 1];
      if (x1 < x0) {
        int tmp = x0;
        x0 = x1;
        x1 = tmp;
      }
      float rx = ox + (float)x0 / (float)PANGO_SCALE;
      float rw = (float)(x1 - x0) / (float)PANGO_SCALE;
      if (rw < 1.f)
        rw = 1.f;
      gtk_snapshot_append_color(snap, &sel, &GRAPHENE_RECT_INIT(rx, ry, rw, rh));
    }
    g_free(ranges);
  } while (pango_layout_iter_next_line(iter));
  pango_layout_iter_free(iter);
}

static void
paint_read_selection(M4rkView *self, GtkSnapshot *snap, double scroll_x)
{
  if (!self->sel_active || !self->sel_start.valid || !self->sel_end.valid)
    return;

  M4TextCaret a = self->sel_start;
  M4TextCaret b = self->sel_end;
  if (caret_cmp(&a, &b) > 0) {
    M4TextCaret t = a;
    a = b;
    b = t;
  }
  if (caret_cmp(&a, &b) == 0)
    return;

  for (gsize bi = a.block_index; bi <= b.block_index; bi++) {
    M4Block *block = &self->doc->blocks[bi];
    const M4BlockLayout *bl = &self->layout->blocks[bi];

    if (block->kind == M4_BLOCK_TABLE) {
      const M4TableLayout *tl = &bl->table;
      double tx = bl->x_offset - scroll_x;
      double ty = bl->y;
      for (gsize r = 0; r < tl->nrows; r++) {
        for (gsize c = 0; c < tl->ncols; c++) {
          if (bi == a.block_index && a.table &&
              table_cell_cmp(r, c, a.table_row, a.table_col) < 0)
            continue;
          if (bi == b.block_index && b.table &&
              table_cell_cmp(r, c, b.table_row, b.table_col) > 0)
            goto table_done;

          int istart = 0;
          int iend = layout_text_len(tl->cells[r * tl->ncols + c]);
          if (bi == a.block_index && a.table && r == a.table_row && c == a.table_col)
            istart = a.index;
          if (bi == b.block_index && b.table && r == b.table_row && c == b.table_col)
            iend = b.index;

          PangoLayout *cell = tl->cells[r * tl->ncols + c];
          double cx = tx + tl->col_x[c];
          double cy = ty + tl->row_y[r];
          paint_layout_selection(snap, cell, cx + self->style.table_pad_x, cy + self->style.table_pad_y,
                                 istart, iend);
        }
      }
    table_done:
      continue;
    }

    int istart = 0;
    int iend = layout_text_len(bl->text.layout);
    if (bi == a.block_index)
      istart = a.index;
    if (bi == b.block_index)
      iend = b.index;

    double tx = bl->x_offset - scroll_x;
    double pad_x = 0;
    double pad_y = 0;
    if (block->kind == M4_BLOCK_CODE) {
      pad_x = self->style.code_pad;
      pad_y = self->style.code_pad;
    }
    paint_layout_selection(snap, bl->text.layout, tx + pad_x, bl->y + pad_y, istart, iend);
  }
}

static void
append_selection_plain(GString *out, M4rkView *view, const M4TextCaret *a, const M4TextCaret *b)
{
  for (gsize bi = a->block_index; bi <= b->block_index; bi++) {
    M4Block *block = &view->doc->blocks[bi];
    const M4BlockLayout *bl = &view->layout->blocks[bi];
    gboolean last_block = bi == b->block_index;

    if (block->kind == M4_BLOCK_TABLE) {
      const M4TableLayout *tl = &bl->table;
      for (gsize r = 0; r < tl->nrows; r++) {
        for (gsize c = 0; c < tl->ncols; c++) {
          if (bi == a->block_index && a->table &&
              table_cell_cmp(r, c, a->table_row, a->table_col) < 0)
            continue;
          if (bi == b->block_index && b->table &&
              table_cell_cmp(r, c, b->table_row, b->table_col) > 0)
            goto table_copy_done;

          char *plain = rich_plain_dup(&block->table.rows[r].cells[c]);
          int len = plain ? (int)strlen(plain) : 0;
          int istart = 0;
          int iend = len;
          if (bi == a->block_index && a->table && r == a->table_row && c == a->table_col)
            istart = a->index;
          if (bi == b->block_index && b->table && r == b->table_row && c == b->table_col)
            iend = b->index;
          if (istart < 0)
            istart = 0;
          if (iend > len)
            iend = len;
          if (istart < iend)
            g_string_append_len(out, plain + istart, (gssize)(iend - istart));
          g_free(plain);

          if (c + 1 < tl->ncols)
            g_string_append_c(out, '\t');
        }
        if (!last_block || r + 1 < tl->nrows)
          g_string_append_c(out, '\n');
      }
    table_copy_done:
      if (!last_block)
        g_string_append_c(out, '\n');
      continue;
    }

    char *plain = NULL;
    if (block->kind == M4_BLOCK_CODE && bl->text.layout) {
      const char *t = pango_layout_get_text(bl->text.layout);
      plain = g_strdup(t ? t : "");
    } else
      plain = rich_plain_dup(&block->text);

    int len = plain ? (int)strlen(plain) : 0;
    int istart = 0;
    int iend = len;
    if (bi == a->block_index)
      istart = a->index;
    if (bi == b->block_index)
      iend = b->index;
    if (istart < 0)
      istart = 0;
    if (iend > len)
      iend = len;
    if (istart < iend)
      g_string_append_len(out, plain + istart, (gssize)(iend - istart));
    g_free(plain);

    if (!last_block)
      g_string_append_c(out, '\n');
  }
}

static void
draw_text_layout(GtkSnapshot *snap, PangoLayout *layout, double x, double y, const M4Color *fg)
{
  if (!layout)
    return;
  GdkRGBA rgba;
  m4_color_to_gdk(fg, &rgba);
  gtk_snapshot_save(snap);
  gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT((float)x, (float)y));
  gtk_snapshot_append_layout(snap, layout, &rgba);
  gtk_snapshot_restore(snap);
}

static double
list_marker_width(PangoContext *ctx, const M4Block *b, const M4Style *style)
{
  char mark[32];
  if (b->list_ordered)
    g_snprintf(mark, sizeof(mark), "%d.", b->list_index);
  else
    g_strlcpy(mark, "•", sizeof(mark));
  PangoLayout *ml = pango_layout_new(ctx);
  pango_layout_set_font_description(ml, style->body);
  pango_layout_set_text(ml, mark, -1);
  int w = 0;
  pango_layout_get_size(ml, &w, NULL);
  g_object_unref(ml);
  return w / (double)PANGO_SCALE + 8;
}

static void
paint_rich_block(GtkSnapshot *snap, const M4Block *b, const M4BlockLayout *bl, double scroll_x,
                 PangoContext *ctx, const M4Style *style)
{
  double x = bl->x_offset - scroll_x;
  M4Color fg = m4_color_fg();
  if (b->kind == M4_BLOCK_LIST_ITEM) {
    M4Color muted = m4_color_muted();
    char mark[32];
    if (b->list_ordered)
      g_snprintf(mark, sizeof(mark), "%d.", b->list_index);
    else
      g_strlcpy(mark, "•", sizeof(mark));
    double mw = list_marker_width(ctx, b, style);
    PangoLayout *mark_layout = pango_layout_new(ctx);
    pango_layout_set_font_description(mark_layout, style->body);
    pango_layout_set_text(mark_layout, mark, -1);
    draw_text_layout(snap, mark_layout, x - mw, bl->y, &muted);
    g_object_unref(mark_layout);
  }
  draw_text_layout(snap, bl->text.layout, x, bl->y, &fg);
}

static void
stroke_rect(GtkSnapshot *snap, double x, double y, double w, double h, const GdkRGBA *color, float lw)
{
  gtk_snapshot_append_color(snap, color, &GRAPHENE_RECT_INIT((float)x, (float)y, (float)w, (float)lw));
  gtk_snapshot_append_color(snap, color, &GRAPHENE_RECT_INIT((float)x, (float)(y + h - lw), (float)w, (float)lw));
  gtk_snapshot_append_color(snap, color, &GRAPHENE_RECT_INIT((float)x, (float)y, (float)lw, (float)h));
  gtk_snapshot_append_color(snap, color, &GRAPHENE_RECT_INIT((float)(x + w - lw), (float)y, (float)lw, (float)h));
}

/* Fills sit under the selection. Borders and text are painted afterwards so the
   highlight stays visible and the grid stays crisp. */
static void
paint_table_fills(GtkSnapshot *snap, const M4Block *b, const M4BlockLayout *bl, double scroll_x)
{
  const M4TableLayout *tl = &bl->table;
  if (tl->nrows == 0)
    return;

  double tx = bl->x_offset - scroll_x;
  double ty = bl->y;
  GdkRGBA hdr_bg, bg;
  M4Color hc = m4_color_table_header_bg();
  M4Color bgc = m4_color_bg();
  m4_color_to_gdk(&hc, &hdr_bg);
  m4_color_to_gdk(&bgc, &bg);

  for (gsize r = 0; r < tl->nrows; r++) {
    double ry = ty + tl->row_y[r];
    gboolean header_row = (r == 0) || b->table.rows[r].is_header;
    for (gsize c = 0; c < tl->ncols; c++) {
      gtk_snapshot_append_color(snap, header_row ? &hdr_bg : &bg,
                                &GRAPHENE_RECT_INIT((float)(tx + tl->col_x[c]), (float)ry,
                                                    (float)tl->col_width[c], (float)tl->row_height[r]));
    }
  }
}

static void
paint_table(GtkSnapshot *snap, const M4BlockLayout *bl, double scroll_x, const M4Style *style)
{
  const M4TableLayout *tl = &bl->table;
  if (tl->nrows == 0)
    return;

  double tx = bl->x_offset - scroll_x;
  double ty = bl->y;
  GdkRGBA border;
  M4Color bc = m4_color_table_border();
  m4_color_to_gdk(&bc, &border);

  for (gsize r = 0; r < tl->nrows; r++) {
    double ry = ty + tl->row_y[r];
    for (gsize c = 0; c < tl->ncols; c++) {
      double cx = tx + tl->col_x[c];
      double cw = tl->col_width[c];
      double rh = tl->row_height[r];
      stroke_rect(snap, cx, ry, cw, rh, &border, (float)style->table_border);
      PangoLayout *cell = tl->cells[r * tl->ncols + c];
      if (cell) {
        gtk_snapshot_save(snap);
        gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT((float)(cx + style->table_pad_x),
                                                           (float)(ry + style->table_pad_y)));
        GdkRGBA fg;
        M4Color fgc = m4_color_fg();
        m4_color_to_gdk(&fgc, &fg);
        gtk_snapshot_append_layout(snap, cell, &fg);
        gtk_snapshot_restore(snap);
      }
    }
  }
}

static void
paint_one_cell_selection(M4rkView *self, GtkSnapshot *snap, gsize bi, gsize r, gsize c, PangoLayout *cell,
                         double ox, double oy)
{
  if (!self->sel_active || !self->sel_start.valid || !self->sel_end.valid || !cell)
    return;

  M4TextCaret a = self->sel_start;
  M4TextCaret b = self->sel_end;
  if (caret_cmp(&a, &b) > 0) {
    M4TextCaret t = a;
    a = b;
    b = t;
  }
  if (caret_cmp(&a, &b) == 0)
    return;
  if (bi < a.block_index || bi > b.block_index)
    return;
  if (bi == a.block_index && a.table && table_cell_cmp(r, c, a.table_row, a.table_col) < 0)
    return;
  if (bi == b.block_index && b.table && table_cell_cmp(r, c, b.table_row, b.table_col) > 0)
    return;

  int istart = 0;
  int iend = layout_text_len(cell);
  if (bi == a.block_index && a.table && r == a.table_row && c == a.table_col)
    istart = a.index;
  if (bi == b.block_index && b.table && r == b.table_row && c == b.table_col)
    iend = b.index;
  paint_layout_selection(snap, cell, ox, oy, istart, iend);
}

static void
paint_pinned_header(GtkSnapshot *snap, M4rkView *self, gsize bi, double scroll_y, double scroll_x,
                    int view_width)
{
  const M4BlockLayout *bl = &self->layout->blocks[bi];
  const M4TableLayout *tl = &bl->table;
  const M4Style *style = &self->style;
  if (tl->nrows == 0)
    return;

  double top = bl->y;
  double bottom = bl->y + bl->table.height;
  if (bottom <= scroll_y || top >= scroll_y)
    return;

  double clip_h = fmin(tl->header_height, bottom - scroll_y);
  if (clip_h <= 0)
    return;

  double tx = bl->x_offset - scroll_x;
  double pin_y = scroll_y;

  GdkRGBA border, hdr_bg;
  M4Color bc = m4_color_table_border();
  M4Color hc = m4_color_table_header_bg();
  m4_color_to_gdk(&bc, &border);
  m4_color_to_gdk(&hc, &hdr_bg);

  gtk_snapshot_save(snap);
  float clip_w = view_width > 0 ? (float)view_width : 100000.f;
  gtk_snapshot_push_clip(snap, &GRAPHENE_RECT_INIT(0, (float)pin_y, clip_w, (float)clip_h));

  for (gsize c = 0; c < tl->ncols; c++) {
    double cx = tx + tl->col_x[c];
    double cw = tl->col_width[c];
    gtk_snapshot_append_color(snap, &hdr_bg,
                            &GRAPHENE_RECT_INIT((float)cx, (float)pin_y, (float)cw, (float)tl->header_height));
    PangoLayout *cell = tl->cells[c];
    paint_one_cell_selection(self, snap, bi, 0, c, cell, cx + style->table_pad_x, pin_y + style->table_pad_y);
    stroke_rect(snap, cx, pin_y, cw, tl->header_height, &border, (float)style->table_border);
    if (cell) {
      gtk_snapshot_save(snap);
      gtk_snapshot_translate(snap, &GRAPHENE_POINT_INIT((float)(cx + style->table_pad_x),
                                                         (float)(pin_y + style->table_pad_y)));
      GdkRGBA fg;
      M4Color fgc = m4_color_fg();
      m4_color_to_gdk(&fgc, &fg);
      gtk_snapshot_append_layout(snap, cell, &fg);
      gtk_snapshot_restore(snap);
    }
  }
  gtk_snapshot_pop(snap);
  gtk_snapshot_restore(snap);
}

static void
paint_block_underlays(M4rkView *self, GtkSnapshot *snapshot, double scroll_x)
{
  for (gsize i = 0; i < self->doc->nblocks; i++) {
    const M4Block *b = &self->doc->blocks[i];
    const M4BlockLayout *bl = &self->layout->blocks[i];
    if (b->kind == M4_BLOCK_CODE) {
      GdkRGBA codebg;
      M4Color cbg = m4_color_code_bg();
      m4_color_to_gdk(&cbg, &codebg);
      double x = bl->x_offset - scroll_x;
      gtk_snapshot_append_color(snapshot, &codebg,
                                &GRAPHENE_RECT_INIT((float)x, (float)bl->y, (float)bl->width,
                                                    (float)bl->text.height));
    } else if (b->kind == M4_BLOCK_TABLE) {
      paint_table_fills(snapshot, b, bl, scroll_x);
    }
  }
}

static void
m4rk_view_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
  M4rkView *self = M4RK_VIEW(widget);
  if (!self->layout || !self->doc)
    return;

  PangoContext *pctx = gtk_widget_get_pango_context(widget);
  GdkRGBA bg;
  M4Color bgc = m4_color_bg();
  m4_color_to_gdk(&bgc, &bg);
  int w = gtk_widget_get_width(widget);
  int h = gtk_widget_get_height(widget);
  gtk_snapshot_append_color(snapshot, &bg, &GRAPHENE_RECT_INIT(0, 0, (float)w, (float)h));

  double scroll_y = view_scroll_y(self);
  double scroll_x = view_scroll_x(self);

  /* Opaque code and table fills used to cover the highlight, so a drag across
     those blocks looked like the selection had skipped them. */
  paint_block_underlays(self, snapshot, scroll_x);
  paint_read_selection(self, snapshot, scroll_x);

  for (gsize i = 0; i < self->doc->nblocks; i++) {
    const M4Block *b = &self->doc->blocks[i];
    const M4BlockLayout *bl = &self->layout->blocks[i];

    if (b->quote_depth > 0) {
      GdkRGBA bar;
      M4Color barc = m4_color_quote_bar();
      m4_color_to_gdk(&barc, &bar);
      double vp_w = self->layout ? self->layout->content_width : (double)view_viewport_width(widget);
      double qx = m4_style_margin_x(&self->style, vp_w) +
                  (b->quote_depth - 1) * (self->style.quote_indent + self->style.quote_bar + 4);
      gtk_snapshot_append_color(snapshot, &bar,
                              &GRAPHENE_RECT_INIT((float)qx, (float)bl->y, (float)self->style.quote_bar,
                                                  (float)bl->height));
    }

    switch (b->kind) {
    case M4_BLOCK_HEADING:
    case M4_BLOCK_PARAGRAPH:
    case M4_BLOCK_LIST_ITEM:
      paint_rich_block(snapshot, b, bl, scroll_x, pctx, &self->style);
      break;
    case M4_BLOCK_CODE: {
      double x = bl->x_offset - scroll_x;
      M4Color fg = m4_color_fg();
      draw_text_layout(snapshot, bl->text.layout, x + self->style.code_pad, bl->y + self->style.code_pad, &fg);
      break;
    }
    case M4_BLOCK_HR: {
      GdkRGBA line;
      M4Color lc = m4_color_table_border();
      m4_color_to_gdk(&lc, &line);
      double x = bl->x_offset - scroll_x;
      gtk_snapshot_append_color(
        snapshot, &line,
        &GRAPHENE_RECT_INIT((float)x, (float)(bl->y + self->style.block_gap / 2), (float)bl->width,
                            (float)self->style.hr_height));
      break;
    }
    case M4_BLOCK_TABLE:
      paint_table(snapshot, bl, scroll_x, &self->style);
      break;
    default:
      break;
    }
  }

  for (gsize i = 0; i < self->doc->nblocks; i++) {
    if (self->doc->blocks[i].kind != M4_BLOCK_TABLE)
      continue;
    paint_pinned_header(snapshot, self, i, scroll_y, scroll_x, w);
  }
}

static GtkSizeRequestMode
m4rk_view_request_mode(GtkWidget *widget)
{
  (void)widget;
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
m4rk_view_measure(GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                  int *minimum_baseline, int *natural_baseline)
{
  M4rkView *self = M4RK_VIEW(widget);
  if (orientation == GTK_ORIENTATION_HORIZONTAL) {
    /* Minimum stays tiny so the window can shrink. Natural grows only when a
       table is wider than the viewport, which turns into a horizontal scroll
       instead of a wrap width for the rest of the document. */
    int w = layout_width_px(self, -1);
    m4rk_view_layout_for_width(self, w);
    int nat = 1;
    if (self->layout && self->layout->total_width > (double)w + 1.0)
      nat = (int)ceil(self->layout->total_width);
    *minimum = 1;
    *natural = nat;
  } else {
    int w = layout_width_px(self, for_size);
    m4rk_view_layout_for_width(self, w);
    int h = self->layout ? (int)ceil(self->layout->total_height) : 1;
    if (h < 1)
      h = 1;
    *minimum = *natural = h;
  }
  if (minimum_baseline)
    *minimum_baseline = -1;
  if (natural_baseline)
    *natural_baseline = -1;
}

static gboolean
m4rk_view_after_allocate(gpointer data)
{
  M4rkView *self = data;
  self->after_alloc_idle = 0;
  if (self->editing)
    m4rk_view_reposition_editor(self);

  int have = gtk_widget_get_height(GTK_WIDGET(self));
  int need = (self->layout && self->doc) ? (int)ceil(self->layout->total_height) : 0;
  if (need > have && have > 0)
    gtk_widget_queue_resize(GTK_WIDGET(self));
  return G_SOURCE_REMOVE;
}

static void
m4rk_view_schedule_after_allocate(M4rkView *self)
{
  if (self->after_alloc_idle)
    return;
  self->after_alloc_idle = g_idle_add(m4rk_view_after_allocate, self);
}

static void
m4rk_view_size_allocate(GtkWidget *widget, int width, int height, int baseline)
{
  M4rkView *self = M4RK_VIEW(widget);
  int layout_w = layout_width_px(self, width);
  gboolean relaid = self->doc && layout_w > 0 && layout_w != self->last_layout_width;
  if (relaid)
    m4rk_view_layout_for_width(self, layout_w);
  GTK_WIDGET_CLASS(m4rk_view_parent_class)->size_allocate(widget, width, height, baseline);

  int need = (self->layout && self->doc) ? (int)ceil(self->layout->total_height) : 0;
  if (self->editing || (relaid && need > height))
    m4rk_view_schedule_after_allocate(self);
}

static void
m4rk_view_dispose(GObject *obj)
{
  M4rkView *self = M4RK_VIEW(obj);
  g_clear_handle_id(&self->after_alloc_idle, g_source_remove);
  g_clear_pointer(&self->context_menu, gtk_widget_unparent);
  g_clear_object(&self->copy_action);
  g_clear_object(&self->select_all_action);
  m4_layout_free(self->layout);
  self->layout = NULL;
  self->doc = NULL;
  G_OBJECT_CLASS(m4rk_view_parent_class)->dispose(obj);
}

static void
m4rk_view_finalize(GObject *obj)
{
  M4rkView *self = M4RK_VIEW(obj);
  m4_style_free(&self->style);
  g_free(self->file_path);
  G_OBJECT_CLASS(m4rk_view_parent_class)->finalize(obj);
}

static void
m4_view_on_drag_begin(GtkGestureDrag *gesture, double start_x, double start_y, gpointer user_data)
{
  M4rkView *self = M4RK_VIEW(user_data);
  if (self->edit_mode_enabled || gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)) != 1)
    return;

  M4TextCaret c;
  if (!caret_at_point(self, start_x, start_y, &c)) {
    m4rk_view_clear_selection(self);
    gtk_widget_queue_draw(GTK_WIDGET(self));
    return;
  }

  self->sel_dragging = TRUE;
  self->sel_drag_x = start_x;
  self->sel_drag_y = start_y;
  self->sel_start = c;
  self->sel_end = c;
  self->sel_active = TRUE;
}

static void
m4_view_on_drag_update(GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer user_data)
{
  M4rkView *self = M4RK_VIEW(user_data);
  if (!self->sel_dragging || self->edit_mode_enabled)
    return;

  M4TextCaret c;
  if (!caret_at_point(self, self->sel_drag_x + offset_x, self->sel_drag_y + offset_y, &c)) {
    gtk_widget_queue_draw(GTK_WIDGET(self));
    return;
  }
  self->sel_end = c;
  self->sel_active = TRUE;
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

static void
m4_view_on_drag_end(GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer user_data)
{
  M4rkView *self = M4RK_VIEW(user_data);
  if (!self->sel_dragging)
    return;
  self->sel_dragging = FALSE;

  M4TextCaret c;
  if (caret_at_point(self, self->sel_drag_x + offset_x, self->sel_drag_y + offset_y, &c))
    self->sel_end = c;

  if (caret_cmp(&self->sel_start, &self->sel_end) == 0)
    m4rk_view_clear_selection(self);
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

static void
m4_view_copy_action(GSimpleAction *action, GVariant *param, gpointer user_data)
{
  (void)action;
  (void)param;
  m4rk_view_copy_selection(M4RK_VIEW(user_data));
}

static void
m4_view_select_all_action(GSimpleAction *action, GVariant *param, gpointer user_data)
{
  (void)action;
  (void)param;
  m4rk_view_select_all(M4RK_VIEW(user_data));
}

static void
m4_view_on_right_click(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  M4rkView *self = M4RK_VIEW(user_data);
  if (n_press != 1 || !self->context_menu)
    return;

  gboolean has_text = self->doc && self->layout && self->doc->nblocks > 0;
  if (self->copy_action)
    g_simple_action_set_enabled(self->copy_action, self->sel_active && self->sel_start.valid &&
                                                        self->sel_end.valid);
  if (self->select_all_action)
    g_simple_action_set_enabled(self->select_all_action, has_text);

  GdkRectangle rect = {(int)x, (int)y, 1, 1};
  gtk_popover_set_pointing_to(GTK_POPOVER(self->context_menu), &rect);
  gtk_popover_popup(GTK_POPOVER(self->context_menu));
  gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void
m4_view_on_click(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  M4rkView *self = M4RK_VIEW(user_data);
  if (n_press != 1 || !self->edit_mode_enabled)
    return;
  gboolean was_editing = self->editing;
  if (was_editing)
    m4rk_view_commit_edit(self);

  M4EditHit hit;
  if (m4rk_view_hit_test(self, x, y, &hit))
    m4rk_view_begin_edit(self, &hit);
  else if (was_editing)
    gtk_widget_grab_focus(GTK_WIDGET(self));
}

static gboolean
m4_view_on_editor_key(GtkEventControllerKey *ctl, guint keyval, guint keycode, GdkModifierType state,
                        gpointer user_data)
{
  M4rkView *self = M4RK_VIEW(user_data);
  if ((state & GDK_CONTROL_MASK) && keyval == GDK_KEY_s) {
    m4rk_view_commit_edit(self);
    return FALSE;
  }
  if (!self->edit.multiline && keyval == GDK_KEY_Return && !(state & GDK_SHIFT_MASK)) {
    m4rk_view_commit_edit(self);
    return TRUE;
  }
  if (self->edit.multiline && (state & GDK_CONTROL_MASK) && keyval == GDK_KEY_Return) {
    m4rk_view_commit_edit(self);
    return TRUE;
  }
  return FALSE;
}

static char *
editor_get_text(GtkWidget *editor)
{
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor));
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds(buf, &start, &end);
  return gtk_text_buffer_get_text(buf, &start, &end, FALSE);
}

static void
editor_set_text(GtkWidget *editor, const char *text)
{
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor));
  gtk_text_buffer_set_text(buf, text ? text : "", -1);
}

static void
m4rk_view_class_init(M4rkViewClass *klass)
{
  GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
  GObjectClass *oc = G_OBJECT_CLASS(klass);
  wc->snapshot = m4rk_view_snapshot;
  wc->measure = m4rk_view_measure;
  wc->size_allocate = m4rk_view_size_allocate;
  wc->get_request_mode = m4rk_view_request_mode;
  oc->dispose = m4rk_view_dispose;
  oc->finalize = m4rk_view_finalize;
  gtk_widget_class_set_css_name(wc, "m4rkview");

  m4rk_view_signals[SIGNAL_CHANGED] =
    g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_FIRST, 0, NULL, NULL, NULL,
                 G_TYPE_NONE, 0);
}

static void
m4rk_view_init(M4rkView *self)
{
  m4_style_init(&self->style);
  self->layout = m4_layout_new();
  gtk_widget_set_focusable(GTK_WIDGET(self), TRUE);

  GtkGesture *click = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
  g_signal_connect(click, "pressed", G_CALLBACK(m4_view_on_click), self);
  gtk_widget_add_controller(GTK_WIDGET(self), GTK_EVENT_CONTROLLER(click));

  GSimpleActionGroup *actions = g_simple_action_group_new();
  self->copy_action = g_simple_action_new("copy", NULL);
  g_signal_connect(self->copy_action, "activate", G_CALLBACK(m4_view_copy_action), self);
  g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(self->copy_action));
  self->select_all_action = g_simple_action_new("select-all", NULL);
  g_signal_connect(self->select_all_action, "activate", G_CALLBACK(m4_view_select_all_action), self);
  g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(self->select_all_action));
  gtk_widget_insert_action_group(GTK_WIDGET(self), "view", G_ACTION_GROUP(actions));
  g_object_unref(actions);

  GMenu *model = g_menu_new();
  g_menu_append(model, "Copy", "view.copy");
  g_menu_append(model, "Select All", "view.select-all");
  self->context_menu = gtk_popover_menu_new_from_model(G_MENU_MODEL(model));
  g_object_unref(model);
  gtk_popover_set_has_arrow(GTK_POPOVER(self->context_menu), FALSE);
  gtk_widget_set_parent(self->context_menu, GTK_WIDGET(self));

  GtkGesture *right = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
  g_signal_connect(right, "pressed", G_CALLBACK(m4_view_on_right_click), self);
  gtk_widget_add_controller(GTK_WIDGET(self), GTK_EVENT_CONTROLLER(right));

  GtkGesture *drag = gtk_gesture_drag_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 1);
  g_signal_connect(drag, "drag-begin", G_CALLBACK(m4_view_on_drag_begin), self);
  g_signal_connect(drag, "drag-update", G_CALLBACK(m4_view_on_drag_update), self);
  g_signal_connect(drag, "drag-end", G_CALLBACK(m4_view_on_drag_end), self);
  gtk_widget_add_controller(GTK_WIDGET(self), GTK_EVENT_CONTROLLER(drag));
}

GtkWidget *
m4rk_view_new(void)
{
  return g_object_new(M4RK_TYPE_VIEW, NULL);
}

void
m4rk_view_set_document(M4rkView *view, M4Document *doc)
{
  view->doc = doc;
  view->last_layout_width = 0;
  m4rk_view_reload_layout(view);
}

M4Document *
m4rk_view_get_document(M4rkView *view)
{
  return view->doc;
}

void
m4rk_view_reload_layout(M4rkView *view)
{
  m4rk_view_reload_layout_from(view, 0);
}

void
m4rk_view_reload_layout_from(M4rkView *view, gsize start_block)
{
  if (!view->doc)
    return;
  int w = gtk_widget_get_width(GTK_WIDGET(view));
  if (w <= 0)
    w = view_viewport_width(GTK_WIDGET(view));
  if (w <= 0)
    w = view->last_layout_width > 0 ? view->last_layout_width : 800;
  PangoContext *ctx = gtk_widget_get_pango_context(GTK_WIDGET(view));
  view->last_layout_width = 0;
  if (start_block == 0)
    m4_layout_rebuild(view->layout, view->doc, ctx, &view->style, w);
  else
    m4_layout_rebuild_from(view->layout, view->doc, ctx, &view->style, w, start_block);
  view->last_layout_width = w;
  gtk_widget_queue_resize(GTK_WIDGET(view));
}

void
m4rk_view_set_file_path(M4rkView *view, const char *path)
{
  g_free(view->file_path);
  view->file_path = path ? g_strdup(path) : NULL;
}

static gboolean
hit_rich_block(M4rkView *view, gsize bi, double x, double y, double scroll_x, M4EditHit *hit)
{
  const M4BlockLayout *bl = &view->layout->blocks[bi];
  M4Block *b = &view->doc->blocks[bi];
  if (!bl->text.layout || !m4_span_valid(b->text.src))
    return FALSE;

  double tx = bl->x_offset - scroll_x;
  if (x < tx - 40)
    return FALSE;

  int lx = (int)((x - tx) * PANGO_SCALE);
  int ly = (int)((y - bl->y) * PANGO_SCALE);
  if (lx < 0)
    lx = 0;
  int index = 0;
  int trailing = 0;
  if (!pango_layout_xy_to_index(bl->text.layout, lx, ly, &index, &trailing))
    return FALSE;

  guint off = 0;
  M4Span use = b->text.src;
  hit->link_markup = FALSE;
  for (gsize r = 0; r < b->text.nruns; r++) {
    M4Run *run = &b->text.runs[r];
    guint len = (guint)strlen(run->text);
    if ((guint)index >= off && (guint)index <= off + len) {
      if (m4_span_valid(run->src))
        use = run->src;
      if ((run->flags & M4_RUN_LINK) && m4_span_valid(run->src)) {
        M4Span expanded;
        if (m4_span_expand_link(m4_document_bytes(view->doc), m4_document_len(view->doc),
                                run->src, &expanded)) {
          use = expanded;
          hit->link_markup = TRUE;
        }
      }
      break;
    }
    off += len;
  }

  hit->block_index = bi;
  hit->table_cell = FALSE;
  hit->multiline = FALSE;
  hit->span = use;
  return m4_span_valid(hit->span);
}

static char *
span_text(const M4Document *doc, M4Span span)
{
  if (!m4_span_valid(span))
    return g_strdup("");
  const char *base = m4_document_bytes(doc);
  return g_strndup(base + span.start, span.end - span.start);
}

static gboolean
hit_table(M4rkView *self, gsize bi, double x, double y, double scroll_x, double scroll_y,
          gsize force_row, M4EditHit *hit)
{
  const M4BlockLayout *bl = &self->layout->blocks[bi];
  const M4TableLayout *tl = &bl->table;
  if (tl->nrows == 0)
    return FALSE;

  double tx = bl->x_offset - scroll_x;
  double ty = bl->y;
  gsize row = force_row;
  if (force_row == G_MAXSIZE) {
    if (y < ty || y >= ty + tl->height)
      return FALSE;
    double ry = y - ty;
    row = 0;
    for (gsize r = 0; r < tl->nrows; r++) {
      if (ry >= tl->row_y[r] && ry < tl->row_y[r] + tl->row_height[r]) {
        row = r;
        break;
      }
    }
  } else {
    ty = scroll_y;
  }

  double cx = x - tx;
  for (gsize c = 0; c < tl->ncols; c++) {
    if (cx < tl->col_x[c] || cx >= tl->col_x[c] + tl->col_width[c])
      continue;
    M4Block *b = &self->doc->blocks[bi];
    if (row >= b->table.nrows || c >= b->table.rows[row].ncells)
      return FALSE;
    hit->block_index = bi;
    hit->table_cell = TRUE;
    hit->table_row = row;
    hit->table_col = c;
    hit->multiline = FALSE;
    hit->link_markup = FALSE;
    hit->span = b->table.rows[row].cells[c].src;
    return m4_span_valid(hit->span);
  }
  return FALSE;
}

gboolean
m4rk_view_hit_test(M4rkView *view, double x, double y, M4EditHit *hit)
{
  if (!view->doc || !view->layout)
    return FALSE;

  double scroll_x = view_scroll_x(view);
  double scroll_y = view_scroll_y(view);

  for (gsize i = 0; i < view->doc->nblocks; i++) {
    M4Block *b = &view->doc->blocks[i];
    const M4BlockLayout *bl = &view->layout->blocks[i];
    if (b->kind == M4_BLOCK_TABLE) {
      if (hit_table(view, i, x, y, scroll_x, scroll_y, G_MAXSIZE, hit))
        return TRUE;
      double top = bl->y;
      double bottom = bl->y + bl->table.height;
      if (top < scroll_y && bottom > scroll_y && y >= scroll_y &&
          y < scroll_y + bl->table.header_height) {
        if (hit_table(view, i, x, y, scroll_x, scroll_y, 0, hit))
          return TRUE;
      }
      continue;
    }
    if (y < bl->y || y >= bl->y + bl->height)
      continue;
    switch (b->kind) {
    case M4_BLOCK_HEADING:
    case M4_BLOCK_PARAGRAPH:
    case M4_BLOCK_LIST_ITEM:
      return hit_rich_block(view, i, x, y, scroll_x, hit);
    case M4_BLOCK_CODE:
      if (!m4_span_valid(b->src))
        break;
      hit->block_index = i;
      hit->table_cell = FALSE;
      hit->multiline = TRUE;
      hit->span = b->src;
      return TRUE;
    default:
      break;
    }
  }
  return FALSE;
}

void
m4rk_view_set_editor(M4rkView *view, GtkWidget *overlay, GtkWidget *editor)
{
  view->overlay = overlay;
  view->editor = editor;
  if (!editor)
    return;

  GtkEventController *ekeys = gtk_event_controller_key_new();
  g_signal_connect(ekeys, "key-pressed", G_CALLBACK(m4_view_on_editor_key), view);
  gtk_widget_add_controller(editor, ekeys);

}

void
m4rk_view_reposition_editor(M4rkView *view)
{
  if (!view->editing || !view->editor || !view->layout)
    return;

  const M4BlockLayout *bl = &view->layout->blocks[view->edit.block_index];
  double scroll_x = view_scroll_x(view);
  double scroll_y = view_scroll_y(view);
  double x = bl->x_offset - scroll_x;
  double y = bl->y;
  double w = bl->width;
  double h = bl->height;

  if (view->edit.table_cell) {
    const M4TableLayout *tl = &bl->table;
    x += tl->col_x[view->edit.table_col];
    w = tl->col_width[view->edit.table_col];
    if (view->edit.table_row == 0 && scroll_y > bl->y && scroll_y < bl->y + bl->table.height)
      y = scroll_y;
    else
      y += tl->row_y[view->edit.table_row];
    h = tl->row_height[view->edit.table_row];
  } else if (view->edit.multiline) {
    h = bl->text.height;
  }

  gtk_widget_set_halign(view->editor, GTK_ALIGN_START);
  gtk_widget_set_valign(view->editor, GTK_ALIGN_START);
  gtk_widget_set_margin_start(view->editor, (int)x);
  gtk_widget_set_margin_top(view->editor, (int)y);
  gtk_widget_set_size_request(view->editor, (int)w, (int)h);
}

gboolean
m4rk_view_begin_edit(M4rkView *view, const M4EditHit *hit)
{
  if (!view->edit_mode_enabled || !view->doc || !view->editor || !hit || !m4_span_valid(hit->span))
    return FALSE;

  if (view->editing)
    m4rk_view_commit_edit(view);

  view->edit = *hit;
  view->editing = TRUE;
  view->edit_opening = TRUE;

  if (GTK_IS_TEXT_VIEW(view->editor))
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view->editor),
                              hit->multiline ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);

  char *initial = span_text(view->doc, hit->span);
  editor_set_text(view->editor, initial);
  g_free(initial);

  m4rk_view_reposition_editor(view);
  gtk_widget_set_visible(view->editor, TRUE);
  gtk_widget_grab_focus(view->editor);
  view->edit_opening = FALSE;
  return TRUE;
}

gboolean
m4rk_view_commit_edit(M4rkView *view)
{
  if (!view->editing || !view->doc || view->edit_opening)
    return FALSE;

  M4Span span = view->edit.span;
  if (!m4_span_valid(span)) {
    view->editing = FALSE;
    gtk_widget_set_visible(view->editor, FALSE);
    return FALSE;
  }

  char *text = editor_get_text(view->editor);
  gsize len = strlen(text);
  if (!view->edit.multiline) {
    for (gsize i = 0; i < len; i++) {
      if (text[i] == '\n' || text[i] == '\r') {
        for (char *p = text; *p; p++) {
          if (*p == '\n' || *p == '\r')
            *p = ' ';
        }
        break;
      }
    }
  }

  view->editing = FALSE;
  gtk_widget_set_visible(view->editor, FALSE);

  GError *err = NULL;
  gboolean ok = m4_document_replace_span(view->doc, span, text, strlen(text), &err);
  g_free(text);
  if (!ok) {
    g_clear_error(&err);
    return FALSE;
  }

  m4rk_view_reload_layout(view);
  m4rk_view_emit_changed(view);
  gtk_widget_queue_draw(GTK_WIDGET(view));
  return TRUE;
}

void
m4rk_view_cancel_edit(M4rkView *view)
{
  view->editing = FALSE;
  if (view->editor)
    gtk_widget_set_visible(view->editor, FALSE);
}

gboolean
m4rk_view_is_editing(M4rkView *view)
{
  return view->editing;
}

void
m4rk_view_set_edit_mode(M4rkView *view, gboolean enabled)
{
  if (!view)
    return;
  if (!enabled && view->editing)
    m4rk_view_cancel_edit(view);
  if (enabled)
    m4rk_view_clear_selection(view);
  view->edit_mode_enabled = enabled;
  gtk_widget_queue_draw(GTK_WIDGET(view));
}

void
m4rk_view_select_all(M4rkView *view)
{
  if (!view || !view->doc || !view->layout || view->doc->nblocks == 0)
    return;

  M4TextCaret start;
  M4TextCaret end;
  gboolean have_start = FALSE;
  gboolean have_end = FALSE;

  for (gsize i = 0; i < view->doc->nblocks; i++) {
    M4Block *b = &view->doc->blocks[i];
    const M4BlockLayout *bl = &view->layout->blocks[i];
    if (!block_takes_caret(b, bl))
      continue;
    if (b->kind == M4_BLOCK_TABLE)
      caret_set_empty(&start, i, TRUE, 0, 0);
    else
      caret_set_empty(&start, i, FALSE, 0, 0);
    have_start = TRUE;
    break;
  }

  for (gsize i = view->doc->nblocks; i > 0; i--) {
    gsize bi = i - 1;
    M4Block *b = &view->doc->blocks[bi];
    const M4BlockLayout *bl = &view->layout->blocks[bi];
    if (!block_takes_caret(b, bl))
      continue;
    end.valid = TRUE;
    end.block_index = bi;
    if (b->kind == M4_BLOCK_TABLE) {
      const M4TableLayout *tl = &bl->table;
      gsize r = tl->nrows - 1;
      gsize c = tl->ncols - 1;
      PangoLayout *cell = tl->cells ? tl->cells[r * tl->ncols + c] : NULL;
      end.table = TRUE;
      end.table_row = r;
      end.table_col = c;
      end.index = layout_text_len(cell);
    } else {
      end.table = FALSE;
      end.table_row = 0;
      end.table_col = 0;
      end.index = layout_text_len(bl->text.layout);
    }
    have_end = TRUE;
    break;
  }

  if (!have_start || !have_end)
    return;

  view->sel_start = start;
  view->sel_end = end;
  view->sel_active = caret_cmp(&start, &end) != 0;
  gtk_widget_queue_draw(GTK_WIDGET(view));
}

gboolean
m4rk_view_copy_selection(M4rkView *view)
{
  if (!view || view->edit_mode_enabled || !view->sel_active || !view->sel_start.valid ||
      !view->sel_end.valid)
    return FALSE;

  M4TextCaret a = view->sel_start;
  M4TextCaret b = view->sel_end;
  if (caret_cmp(&a, &b) > 0) {
    M4TextCaret t = a;
    a = b;
    b = t;
  }
  if (caret_cmp(&a, &b) == 0)
    return FALSE;

  GString *out = g_string_new(NULL);
  append_selection_plain(out, view, &a, &b);
  if (out->len == 0) {
    g_string_free(out, TRUE);
    return FALSE;
  }

  GdkDisplay *dpy = gtk_widget_get_display(GTK_WIDGET(view));
  GdkClipboard *cb = gdk_display_get_clipboard(dpy);
  gdk_clipboard_set_text(cb, out->str);
  g_string_free(out, TRUE);
  return TRUE;
}

gboolean
m4rk_view_get_edit_mode(M4rkView *view)
{
  return view && view->edit_mode_enabled;
}
