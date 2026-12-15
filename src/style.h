#ifndef M4RK_STYLE_H
#define M4RK_STYLE_H

#include <pango/pango.h>

typedef struct {
  PangoFontDescription *body;
  PangoFontDescription *mono;
  PangoFontDescription *h1;
  PangoFontDescription *h2;
  PangoFontDescription *h3;
  PangoFontDescription *h4;
  PangoFontDescription *h5;
  PangoFontDescription *h6;
  double margin_x_frac; /* horizontal inset as fraction of viewport width (each side) */
  double margin_y;
  double block_gap;
  double line_spacing;
  double quote_indent;
  double quote_bar;
  double list_indent;
  double table_pad_x;
  double table_pad_y;
  double table_border;
  double code_pad;
  double hr_height;
} M4Style;

typedef struct {
  double r, g, b, a;
} M4Color;

void m4_style_init(M4Style *s);
void m4_style_free(M4Style *s);

double m4_style_margin_x(const M4Style *s, double viewport_width);

PangoFontDescription *m4_style_heading_font(const M4Style *s, int level);

M4Color m4_color_bg(void);
M4Color m4_color_fg(void);
M4Color m4_color_muted(void);
M4Color m4_color_link(void);
M4Color m4_color_code_bg(void);
M4Color m4_color_quote_bar(void);
M4Color m4_color_table_border(void);
M4Color m4_color_table_header_bg(void);

void m4rk_theme_set_dark(gboolean dark);
gboolean m4rk_theme_is_dark(void);

#endif
