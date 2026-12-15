#ifndef M4RK_VIEW_H
#define M4RK_VIEW_H

#include "doc.h"
#include "layout.h"
#include "style.h"

#include <gtk/gtk.h>

#define M4RK_TYPE_VIEW (m4rk_view_get_type())
G_DECLARE_FINAL_TYPE(M4rkView, m4rk_view, M4RK, VIEW, GtkWidget)

typedef struct {
  gsize block_index;
  gsize table_row;
  gsize table_col;
  gboolean table_cell;
  gboolean multiline;
  gboolean link_markup;
  M4Span span;
} M4EditHit;

GtkWidget *m4rk_view_new(void);

void m4rk_view_set_document(M4rkView *view, M4Document *doc);
M4Document *m4rk_view_get_document(M4rkView *view);

void m4rk_view_reload_layout(M4rkView *view);
void m4rk_view_reload_layout_from(M4rkView *view, gsize start_block);

void m4rk_view_set_file_path(M4rkView *view, const char *path);

void m4rk_view_set_editor(M4rkView *view, GtkWidget *overlay, GtkWidget *editor);

gboolean m4rk_view_hit_test(M4rkView *view, double x, double y, M4EditHit *hit);
gboolean m4rk_view_begin_edit(M4rkView *view, const M4EditHit *hit);
gboolean m4rk_view_commit_edit(M4rkView *view);
void m4rk_view_cancel_edit(M4rkView *view);
gboolean m4rk_view_is_editing(M4rkView *view);
void m4rk_view_reposition_editor(M4rkView *view);

void m4rk_view_set_edit_mode(M4rkView *view, gboolean enabled);
gboolean m4rk_view_get_edit_mode(M4rkView *view);

gboolean m4rk_view_copy_selection(M4rkView *view);
void m4rk_view_select_all(M4rkView *view);

#endif
