#include "style.h"

static gboolean theme_dark = TRUE;

void
m4rk_theme_set_dark(gboolean dark)
{
  theme_dark = dark;
}

gboolean
m4rk_theme_is_dark(void)
{
  return theme_dark;
}

void
m4_style_init(M4Style *s)
{
  s->body = pango_font_description_from_string("Sans 11");
  s->mono = pango_font_description_from_string("Monospace 10");
  s->h1 = pango_font_description_from_string("Sans Bold 22");
  s->h2 = pango_font_description_from_string("Sans Bold 18");
  s->h3 = pango_font_description_from_string("Sans Bold 15");
  s->h4 = pango_font_description_from_string("Sans Bold 13");
  s->h5 = pango_font_description_from_string("Sans Bold 12");
  s->h6 = pango_font_description_from_string("Sans Bold 11");
  s->margin_x_frac = 0.10;
  s->margin_y = 20;
  s->block_gap = 12;
  s->line_spacing = 1.25;
  s->quote_indent = 16;
  s->quote_bar = 3;
  s->list_indent = 24;
  s->table_pad_x = 8;
  s->table_pad_y = 6;
  s->table_border = 1;
  s->code_pad = 10;
  s->hr_height = 1;
}

double
m4_style_margin_x(const M4Style *s, double viewport_width)
{
  if (viewport_width <= 0)
    return 0;
  return viewport_width * s->margin_x_frac;
}

void
m4_style_free(M4Style *s)
{
  pango_font_description_free(s->body);
  pango_font_description_free(s->mono);
  pango_font_description_free(s->h1);
  pango_font_description_free(s->h2);
  pango_font_description_free(s->h3);
  pango_font_description_free(s->h4);
  pango_font_description_free(s->h5);
  pango_font_description_free(s->h6);
}

PangoFontDescription *
m4_style_heading_font(const M4Style *s, int level)
{
  switch (level) {
  case 1: return pango_font_description_copy(s->h1);
  case 2: return pango_font_description_copy(s->h2);
  case 3: return pango_font_description_copy(s->h3);
  case 4: return pango_font_description_copy(s->h4);
  case 5: return pango_font_description_copy(s->h5);
  default: return pango_font_description_copy(s->h6);
  }
}

M4Color
m4_color_bg(void)
{
  if (theme_dark)
    return (M4Color){0.12, 0.12, 0.13, 1};
  return (M4Color){0.97, 0.97, 0.98, 1};
}

M4Color
m4_color_fg(void)
{
  if (theme_dark)
    return (M4Color){0.88, 0.88, 0.88, 1};
  return (M4Color){0.12, 0.12, 0.14, 1};
}

M4Color
m4_color_muted(void)
{
  if (theme_dark)
    return (M4Color){0.65, 0.65, 0.68, 1};
  return (M4Color){0.45, 0.45, 0.48, 1};
}

M4Color
m4_color_link(void)
{
  return (M4Color){0.10, 0.61, 0.66, 1};
}

M4Color
m4_color_code_bg(void)
{
  if (theme_dark)
    return (M4Color){0.18, 0.18, 0.20, 1};
  return (M4Color){0.92, 0.92, 0.94, 1};
}

M4Color
m4_color_quote_bar(void)
{
  return (M4Color){0.10, 0.61, 0.66, 0.8};
}

M4Color
m4_color_table_border(void)
{
  if (theme_dark)
    return (M4Color){0.35, 0.35, 0.38, 1};
  return (M4Color){0.78, 0.78, 0.82, 1};
}

M4Color
m4_color_table_header_bg(void)
{
  if (theme_dark)
    return (M4Color){0.16, 0.16, 0.18, 1};
  return (M4Color){0.90, 0.90, 0.93, 1};
}
