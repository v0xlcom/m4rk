#ifndef M4RK_LAYOUT_H
#define M4RK_LAYOUT_H

#include "doc.h"
#include "style.h"

#include <pango/pango.h>

typedef struct {
  PangoLayout *layout;
  double height;
} M4TextLayout;

typedef struct {
  gsize ncols;
  gsize nrows;
  double *col_width;
  double *col_x;
  double *row_height;
  double *row_y;
  double header_height;
  double width;
  double height;
  PangoLayout **cells;
} M4TableLayout;

typedef struct {
  double y;
  double height;
  double width;
  double x_offset;
  M4TextLayout text;
  M4TableLayout table;
} M4BlockLayout;

typedef struct {
  double content_width;
  double total_height;
  double total_width;
  M4BlockLayout *blocks;
  gsize nblocks;
} M4Layout;

M4Layout *m4_layout_new(void);
void m4_layout_free(M4Layout *layout);

void m4_layout_rebuild(M4Layout *layout, const M4Document *doc, PangoContext *ctx,
                       const M4Style *style, double viewport_width);

void m4_layout_rebuild_from(M4Layout *layout, const M4Document *doc, PangoContext *ctx,
                            const M4Style *style, double viewport_width, gsize start_block);

const M4BlockLayout *m4_layout_block(const M4Layout *layout, gsize index);

#endif
