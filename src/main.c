#include "doc.h"
#include "style.h"
#include "view.h"

#include <gtk/gtk.h>
#include <unistd.h>

typedef struct {
  GtkApplication *app;
  GtkWindow *window;
  GtkScrolledWindow *scroll;
  GtkWidget *overlay;
  GtkWidget *editor;
  GtkWidget *source;
  GtkWidget *stack;
  GtkWidget *edit_save_btn;
  GtkWidget *theme_btn;
  GtkCssProvider *app_css;
  gboolean theme_css_installed;
  M4rkView *view;
  M4Document *doc;
  char *path;
  gboolean edit_mode;
} AppState;

static void apply_app_theme_css(AppState *st);
static void sync_toolbar(AppState *st);

static void
update_title(AppState *st)
{
  if (!st->path) {
    gtk_window_set_title(GTK_WINDOW(st->window), "m4rk");
    return;
  }
  const char *base = g_path_get_basename(st->path);
  char *title = g_strdup_printf("%s%s — m4rk", st->doc->dirty ? "*" : "", base);
  gtk_window_set_title(GTK_WINDOW(st->window), title);
  g_free(title);
}

static void
on_doc_changed(M4rkView *view, gpointer user_data)
{
  update_title(user_data);
}

static char *
source_text(AppState *st)
{
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(st->source));
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds(buf, &start, &end);
  return gtk_text_buffer_get_text(buf, &start, &end, FALSE);
}

static void
show_preview(AppState *st)
{
  gtk_stack_set_visible_child_name(GTK_STACK(st->stack), "view");
}

static void
leave_edit_mode(AppState *st)
{
  if (!st->edit_mode)
    return;
  st->edit_mode = FALSE;
  m4rk_view_cancel_edit(st->view);
  m4rk_view_set_edit_mode(st->view, FALSE);
  show_preview(st);
  sync_toolbar(st);
}

/* Replace the whole document with the source editor contents. */
static gboolean
apply_source_edit(AppState *st)
{
  char *text = source_text(st);
  gsize len = strlen(text);
  gsize old_len = m4_document_len(st->doc);
  const char *old = m4_document_bytes(st->doc);
  if (old && old_len == len && memcmp(old, text, len) == 0) {
    g_free(text);
    return TRUE;
  }

  GError *err = NULL;
  gboolean ok;
  if (old_len == 0)
    ok = m4_document_insert_at(st->doc, 0, text, len, &err);
  else {
    M4Span span = {.start = 0, .end = old_len};
    ok = m4_document_replace_span(st->doc, span, text, len, &err);
  }
  g_free(text);
  if (!ok) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(st->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                          GTK_BUTTONS_OK, "Could not apply edits");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s",
                                            err ? err->message : "Unknown error");
    g_signal_connect_swapped(d, "response", G_CALLBACK(gtk_window_destroy), d);
    gtk_window_present(GTK_WINDOW(d));
    g_clear_error(&err);
    return FALSE;
  }
  m4rk_view_set_document(st->view, st->doc);
  update_title(st);
  return TRUE;
}

static void
open_path(AppState *st, const char *path)
{
  leave_edit_mode(st);
  if (m4rk_view_is_editing(st->view))
    m4rk_view_commit_edit(st->view);

  GError *err = NULL;
  if (!m4_document_load_file(st->doc, path, &err)) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(st->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                          GTK_BUTTONS_OK, "Could not open file");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", err->message);
    g_signal_connect_swapped(d, "response", G_CALLBACK(gtk_window_destroy), d);
    gtk_window_present(GTK_WINDOW(d));
    g_clear_error(&err);
    return;
  }
  g_free(st->path);
  st->path = g_strdup(path);
  m4rk_view_set_document(st->view, st->doc);
  m4rk_view_set_file_path(st->view, st->path);
  update_title(st);
}

static gboolean
save_path(AppState *st)
{
  if (!st->path)
    return FALSE;
  if (st->edit_mode) {
    if (!apply_source_edit(st))
      return FALSE;
  } else if (m4rk_view_is_editing(st->view)) {
    m4rk_view_commit_edit(st->view);
  }

  GError *err = NULL;
  if (!m4_document_save_file(st->doc, st->path, &err)) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(st->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                          GTK_BUTTONS_OK, "Could not save file");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", err->message);
    g_signal_connect_swapped(d, "response", G_CALLBACK(gtk_window_destroy), d);
    gtk_window_present(GTK_WINDOW(d));
    g_clear_error(&err);
    return FALSE;
  }
  update_title(st);
  return TRUE;
}

static void
on_open_finish(GObject *src, GAsyncResult *res, gpointer data)
{
  AppState *st = data;
  GError *err = NULL;
  GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, &err);
  if (!file) {
    g_clear_error(&err);
    return;
  }
  char *path = g_file_get_path(file);
  if (path) {
    open_path(st, path);
    g_free(path);
  }
  g_object_unref(file);
}

static void
on_open(GSimpleAction *action, GVariant *param, gpointer user_data)
{
  AppState *st = user_data;
  GtkFileDialog *dlg = gtk_file_dialog_new();
  gtk_file_dialog_set_title(dlg, "Open Markdown");
  gtk_file_dialog_open(dlg, st->window, NULL, on_open_finish, st);
}

static void
on_save(GSimpleAction *action, GVariant *param, gpointer user_data)
{
  save_path(user_data);
}

static void
on_undo(GSimpleAction *action, GVariant *param, gpointer user_data)
{
  AppState *st = user_data;
  if (m4rk_view_is_editing(st->view))
    m4rk_view_cancel_edit(st->view);
  if (m4_document_undo(st->doc)) {
    m4rk_view_set_document(st->view, st->doc);
    update_title(st);
  }
}

static void
on_quit(GSimpleAction *action, GVariant *param, gpointer user_data)
{
  g_application_quit(G_APPLICATION(user_data));
}

static const char *
pick_first_icon(GtkIconTheme *theme, const char **names)
{
  for (int i = 0; names[i]; i++) {
    if (gtk_icon_theme_has_icon(theme, names[i]))
      return names[i];
  }
  return NULL;
}

static void
set_icon_contrast(GtkWidget *btn, gboolean light_icon)
{
  if (light_icon) {
    gtk_widget_add_css_class(btn, "m4rk-on-dark");
    gtk_widget_remove_css_class(btn, "m4rk-on-light");
  } else {
    gtk_widget_add_css_class(btn, "m4rk-on-light");
    gtk_widget_remove_css_class(btn, "m4rk-on-dark");
  }
}

static void
sync_toolbar(AppState *st)
{
  if (!st->edit_save_btn)
    return;

  set_icon_contrast(st->edit_save_btn, m4rk_theme_is_dark());

  GtkIconTheme *theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(st->edit_save_btn));
  if (st->edit_mode) {
    const char *save_icons[] = {"media-floppy-symbolic", "document-save-symbolic", NULL};
    const char *icon = pick_first_icon(theme, save_icons);
    if (icon)
      gtk_button_set_icon_name(GTK_BUTTON(st->edit_save_btn), icon);
    else
      gtk_button_set_label(GTK_BUTTON(st->edit_save_btn), "Save");
    gtk_widget_set_tooltip_text(st->edit_save_btn, "Save file");
    gtk_widget_set_sensitive(st->edit_save_btn, st->path != NULL);
  } else {
    const char *edit_icons[] = {"document-edit-symbolic", "text-editor-symbolic",
                                "accessories-text-editor-symbolic", NULL};
    const char *icon = pick_first_icon(theme, edit_icons);
    if (icon)
      gtk_button_set_icon_name(GTK_BUTTON(st->edit_save_btn), icon);
    else
      gtk_button_set_label(GTK_BUTTON(st->edit_save_btn), "Edit");
    gtk_widget_set_tooltip_text(st->edit_save_btn, "Edit document");
    gtk_widget_set_sensitive(st->edit_save_btn, TRUE);
  }
}

static gboolean
widget_is_under_button(GtkWidget *widget, GtkWidget *stop)
{
  for (GtkWidget *w = widget; w && w != stop; w = gtk_widget_get_parent(w)) {
    if (GTK_IS_BUTTON(w))
      return TRUE;
  }
  return FALSE;
}

static void
on_toolbar_pressed(GtkGestureClick *gesture, int n_press, double x, double y, gpointer user_data)
{
  GtkWidget *toolbar = user_data;
  GtkWidget *picked;
  GtkNative *native;
  GdkSurface *surface;
  graphene_point_t p;
  double nx, ny;

  if (n_press != 1)
    return;

  picked = gtk_widget_pick(toolbar, x, y, GTK_PICK_DEFAULT);
  if (widget_is_under_button(picked, toolbar))
    return;

  native = gtk_widget_get_native(toolbar);
  if (!native)
    return;
  surface = gtk_native_get_surface(native);
  if (!GDK_IS_TOPLEVEL(surface))
    return;

  if (!gtk_widget_compute_point(toolbar, GTK_WIDGET(native), &GRAPHENE_POINT_INIT(x, y), &p))
    graphene_point_init(&p, x, y);
  gtk_native_get_surface_transform(native, &nx, &ny);

  gdk_toplevel_begin_move(GDK_TOPLEVEL(surface), gtk_gesture_get_device(GTK_GESTURE(gesture)),
                          GDK_BUTTON_PRIMARY, p.x + nx, p.y + ny,
                          gtk_event_controller_get_current_event_time(GTK_EVENT_CONTROLLER(gesture)));
  gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void
on_edit_save_clicked(GtkButton *btn, gpointer user_data)
{
  AppState *st = user_data;
  if (!st->edit_mode) {
    const char *bytes = m4_document_bytes(st->doc);
    gsize len = m4_document_len(st->doc);
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(st->source));
    gtk_text_buffer_set_text(buf, bytes ? bytes : "", (int)len);
    st->edit_mode = TRUE;
    m4rk_view_set_edit_mode(st->view, FALSE);
    gtk_stack_set_visible_child_name(GTK_STACK(st->stack), "edit");
    sync_toolbar(st);
    gtk_widget_grab_focus(st->source);
    return;
  }
  if (save_path(st))
    leave_edit_mode(st);
}

static void
apply_app_theme_css(AppState *st)
{
  if (!st->app_css)
    st->app_css = gtk_css_provider_new();

  const gboolean dark = m4rk_theme_is_dark();
  const char *toolbar_bg = dark ? "#1d1d21" : "#f0f0f2";
  const char *toolbar_fg = dark ? "#e8e8e8" : "#1a1a1e";
  const char *bar_line = dark ? "#8a8a94" : "#6a6a72";
  const char *edit_bg = dark ? "#2a2a2f" : "#ffffff";
  const char *edit_fg = dark ? "#e8e8e8" : "#1a1a1e";

  char *css = g_strdup_printf(
    ".m4rk-toolbar { background-color: %s; color: %s; border-bottom: 1px solid %s; padding: 6px "
    "10px; box-shadow: none; }\n"
    "scrolledwindow.m4rk-scroll { border: none; box-shadow: none; }\n"
    ".m4rk-toolbar button.m4rk-icon-btn { padding: 6px; min-width: 2.25rem; min-height: "
    "2.25rem; border-radius: 6px; }\n"
    ".m4rk-toolbar button.m4rk-icon-btn image { -gtk-icon-size: 18px; }\n"
    ".m4rk-toolbar button.m4rk-on-dark, .m4rk-toolbar button.m4rk-on-dark:hover, "
    ".m4rk-toolbar button.m4rk-on-dark:active { background: #252528; color: #f4f4f5; "
    "border: 1px solid #3d3d44; box-shadow: none; }\n"
    ".m4rk-toolbar button.m4rk-on-dark image { color: #f4f4f5; -gtk-icon-filter: brightness(0) "
    "invert(1); }\n"
    ".m4rk-toolbar button.m4rk-on-light, .m4rk-toolbar button.m4rk-on-light:hover, "
    ".m4rk-toolbar button.m4rk-on-light:active { background: #ffffff; color: #121214; "
    "border: 1px solid #c6c6cc; box-shadow: none; }\n"
    ".m4rk-toolbar button.m4rk-on-light image { color: #121214; -gtk-icon-filter: brightness(0); }\n"
    ".m4rk-toolbar button.m4rk-icon-btn:disabled { opacity: 0.45; }\n"
    "textview.m4rk-edit { background-color: %s; color: %s; padding: 6px; border: 2px solid "
    "#199ca8; border-radius: 4px; }\n"
    "textview.m4rk-source { background-color: %s; color: %s; padding: 12px; }\n",
    toolbar_bg, toolbar_fg, bar_line, edit_bg, edit_fg, edit_bg, edit_fg);
  if (!st->theme_css_installed) {
    GdkDisplay *dpy = gdk_display_get_default();
    gtk_style_context_add_provider_for_display(dpy, GTK_STYLE_PROVIDER(st->app_css),
                                             GTK_STYLE_PROVIDER_PRIORITY_USER);
    st->theme_css_installed = TRUE;
  }
  gtk_css_provider_load_from_string(st->app_css, css);
  g_free(css);
}

static const char *
theme_pick_icon(GtkIconTheme *theme, gboolean dark)
{
  const char *sun[] = {"weather-clear-symbolic", "weather-clear", "weather-sunny-symbolic", NULL};
  const char *moon[] = {"weather-clear-night-symbolic", "weather-clear-night",
                        "weather-night-clear-symbolic", NULL};
  return pick_first_icon(theme, dark ? sun : moon);
}

static void
theme_button_sync(GtkWidget *btn)
{
  GtkIconTheme *theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(btn));
  const gboolean dark = m4rk_theme_is_dark();
  const char *icon = theme_pick_icon(theme, dark);

  gtk_widget_set_tooltip_text(btn, dark ? "Switch to light theme" : "Switch to dark theme");
  set_icon_contrast(btn, dark);

  if (icon)
    gtk_button_set_icon_name(GTK_BUTTON(btn), icon);
  else
    gtk_button_set_label(GTK_BUTTON(btn), dark ? "Light" : "Dark");
}

static void
on_theme_clicked(GtkButton *btn, gpointer user_data)
{
  AppState *st = user_data;
  m4rk_theme_set_dark(!m4rk_theme_is_dark());
  apply_app_theme_css(st);
  theme_button_sync(st->theme_btn);
  sync_toolbar(st);
  gtk_widget_queue_draw(GTK_WIDGET(st->view));
}

static gboolean
on_key(GtkEventControllerKey *ctl, guint keyval, guint keycode, GdkModifierType state, gpointer user_data)
{
  AppState *st = user_data;
  GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(st->scroll);
  GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(st->scroll);
  double page = gtk_adjustment_get_page_size(v);

  if (st->edit_mode && !(state & GDK_CONTROL_MASK))
    return FALSE;

  if (state & GDK_CONTROL_MASK) {
    if (keyval == GDK_KEY_o) {
      on_open(NULL, NULL, st);
      return TRUE;
    }
    if (keyval == GDK_KEY_s) {
      on_save(NULL, NULL, st);
      return TRUE;
    }
    if (keyval == GDK_KEY_z) {
      if (st->edit_mode)
        return FALSE;
      on_undo(NULL, NULL, st);
      return TRUE;
    }
    if (keyval == GDK_KEY_q) {
      on_quit(NULL, NULL, st->app);
      return TRUE;
    }
    if (!st->edit_mode && (keyval == GDK_KEY_a || keyval == GDK_KEY_A)) {
      m4rk_view_select_all(st->view);
      return TRUE;
    }
    if (!st->edit_mode && (keyval == GDK_KEY_c || keyval == GDK_KEY_C || keyval == GDK_KEY_Insert)) {
      if (m4rk_view_copy_selection(st->view))
        return TRUE;
    }
  }

  if (st->edit_mode || m4rk_view_is_editing(st->view))
    return FALSE;

  switch (keyval) {
  case GDK_KEY_Page_Down:
    gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) + page);
    return TRUE;
  case GDK_KEY_Page_Up:
    gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) - page);
    return TRUE;
  case GDK_KEY_End:
    gtk_adjustment_set_value(v, gtk_adjustment_get_upper(v) - gtk_adjustment_get_page_size(v));
    return TRUE;
  case GDK_KEY_Home:
    gtk_adjustment_set_value(v, 0);
    return TRUE;
  case GDK_KEY_Left:
    gtk_adjustment_set_value(h, gtk_adjustment_get_value(h) - 40);
    return TRUE;
  case GDK_KEY_Right:
    gtk_adjustment_set_value(h, gtk_adjustment_get_value(h) + 40);
    return TRUE;
  default:
    break;
  }
  return FALSE;
}

static void
scroll_changed(GtkAdjustment *adj, gpointer user_data)
{
  AppState *st = user_data;
  gtk_widget_queue_draw(GTK_WIDGET(st->view));
  m4rk_view_reposition_editor(st->view);
}

static void
on_app_open(GtkApplication *app, GFile **files, int n_files, const char *hint, gpointer user_data)
{
  if (n_files < 1 || !files[0])
    return;

  char *path = g_file_get_path(files[0]);
  if (!path)
    return;

  AppState *st = g_object_get_data(G_OBJECT(app), "app-state");
  if (st && st->view) {
    open_path(st, path);
    gtk_window_present(GTK_WINDOW(st->window));
  } else {
    g_object_set_data_full(G_OBJECT(app), "cli-path", g_strdup(path), g_free);
    if (!gtk_application_get_active_window(app))
      g_application_activate(G_APPLICATION(app));
  }
  g_free(path);
}

static void
activate(GtkApplication *app, gpointer user_data)
{
  GtkWindow *existing = gtk_application_get_active_window(app);
  if (existing) {
    gtk_window_present(existing);
    return;
  }

  AppState *st = g_new0(AppState, 1);
  st->app = app;
  st->doc = m4_document_new();

  GtkWidget *win = gtk_application_window_new(app);
  st->window = GTK_WINDOW(win);
  gtk_window_set_default_size(st->window, 900, 600);
  gtk_window_set_title(st->window, "m4rk");
  st->scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
  gtk_widget_add_css_class(GTK_WIDGET(st->scroll), "m4rk-scroll");
  gtk_scrolled_window_set_policy(st->scroll, GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

  st->overlay = gtk_overlay_new();
  st->view = g_object_new(M4RK_TYPE_VIEW, NULL);
  gtk_overlay_set_child(GTK_OVERLAY(st->overlay), GTK_WIDGET(st->view));

  st->editor = gtk_text_view_new();
  gtk_text_view_set_monospace(GTK_TEXT_VIEW(st->editor), TRUE);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(st->editor), GTK_WRAP_WORD_CHAR);
  gtk_widget_set_visible(st->editor, FALSE);
  gtk_widget_set_can_focus(st->editor, TRUE);
  gtk_widget_add_css_class(st->editor, "m4rk-edit");
  gtk_overlay_add_overlay(GTK_OVERLAY(st->overlay), st->editor);

  apply_app_theme_css(st);

  m4rk_view_set_editor(st->view, st->overlay, st->editor);
  m4rk_view_set_edit_mode(st->view, FALSE);
  g_signal_connect(st->view, "changed", G_CALLBACK(on_doc_changed), st);

  st->source = gtk_text_view_new();
  gtk_text_view_set_monospace(GTK_TEXT_VIEW(st->source), TRUE);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(st->source), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(st->source), 16);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(st->source), 16);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(st->source), 12);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(st->source), 12);
  gtk_widget_set_hexpand(st->source, TRUE);
  gtk_widget_set_vexpand(st->source, TRUE);
  gtk_widget_add_css_class(st->source, "m4rk-source");

  st->stack = gtk_stack_new();
  gtk_stack_set_transition_type(GTK_STACK(st->stack), GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_stack_add_named(GTK_STACK(st->stack), st->overlay, "view");
  gtk_stack_add_named(GTK_STACK(st->stack), st->source, "edit");
  gtk_stack_set_visible_child_name(GTK_STACK(st->stack), "view");

  gtk_scrolled_window_set_child(st->scroll, st->stack);
  GtkWidget *vp = gtk_widget_get_parent(st->stack);
  if (GTK_IS_VIEWPORT(vp))
    gtk_scrollable_set_hscroll_policy(GTK_SCROLLABLE(vp), GTK_SCROLL_NATURAL);

  g_signal_connect(gtk_scrolled_window_get_vadjustment(st->scroll), "value-changed", G_CALLBACK(scroll_changed),
                   st);
  g_signal_connect(gtk_scrolled_window_get_hadjustment(st->scroll), "value-changed", G_CALLBACK(scroll_changed),
                   st);

  GtkEventController *keys = gtk_event_controller_key_new();
  g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), st);
  gtk_widget_add_controller(GTK_WIDGET(st->window), keys);

  GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class(toolbar, "m4rk-toolbar");
  gtk_widget_set_hexpand(toolbar, TRUE);

  st->edit_save_btn = gtk_button_new();
  gtk_widget_add_css_class(st->edit_save_btn, "m4rk-icon-btn");
  gtk_widget_add_css_class(st->edit_save_btn, "m4rk-edit-save-btn");
  gtk_widget_set_halign(st->edit_save_btn, GTK_ALIGN_START);
  g_signal_connect(st->edit_save_btn, "clicked", G_CALLBACK(on_edit_save_clicked), st);
  gtk_box_append(GTK_BOX(toolbar), st->edit_save_btn);

  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(spacer, TRUE);
  gtk_box_append(GTK_BOX(toolbar), spacer);

  st->theme_btn = gtk_button_new();
  gtk_widget_add_css_class(st->theme_btn, "m4rk-icon-btn");
  gtk_widget_add_css_class(st->theme_btn, "m4rk-theme-btn");
  set_icon_contrast(st->theme_btn, TRUE);
  theme_button_sync(st->theme_btn);
  g_signal_connect(st->theme_btn, "clicked", G_CALLBACK(on_theme_clicked), st);
  gtk_box_append(GTK_BOX(toolbar), st->theme_btn);

  /* Press on the bar (not the buttons) starts a window move in this event,
     so Wayland still accepts the pointer serial. */
  GtkGesture *bar_drag = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bar_drag), GDK_BUTTON_PRIMARY);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(bar_drag), GTK_PHASE_CAPTURE);
  g_signal_connect(bar_drag, "pressed", G_CALLBACK(on_toolbar_pressed), toolbar);
  gtk_widget_add_controller(toolbar, GTK_EVENT_CONTROLLER(bar_drag));

  gtk_box_append(GTK_BOX(root), toolbar);
  gtk_box_append(GTK_BOX(root), GTK_WIDGET(st->scroll));
  gtk_widget_set_vexpand(GTK_WIDGET(st->scroll), TRUE);
  gtk_window_set_child(GTK_WINDOW(st->window), root);

  sync_toolbar(st);

  const GActionEntry actions[] = {
    {"open", on_open, NULL, NULL, NULL},
    {"save", on_save, NULL, NULL, NULL},
    {"undo", on_undo, NULL, NULL, NULL},
    {"quit", on_quit, NULL, NULL, NULL},
  };
  g_action_map_add_action_entries(G_ACTION_MAP(app), actions, G_N_ELEMENTS(actions), st);
  gtk_application_set_accels_for_action(app, "app.open", (const char *[]){"<Control>o", NULL});
  gtk_application_set_accels_for_action(app, "app.save", (const char *[]){"<Control>s", NULL});
  gtk_application_set_accels_for_action(app, "app.undo", (const char *[]){"<Control>z", NULL});
  gtk_application_set_accels_for_action(app, "app.quit", (const char *[]){"<Control>q", NULL});

  g_object_set_data(G_OBJECT(app), "app-state", st);

  const char *arg = g_object_get_data(G_OBJECT(app), "cli-path");
  if (arg)
    open_path(st, arg);

  gtk_window_present(st->window);
}

static void
app_state_free(gpointer p)
{
  AppState *st = p;
  if (st->app_css)
    g_object_unref(st->app_css);
  g_free(st->path);
  m4_document_free(st->doc);
  g_free(st);
}

int
main(int argc, char **argv)
{
  g_message("m4rk starting (pid %d)", (int)getpid());

  GtkApplication *app =
    gtk_application_new("com.m4rk.reader", G_APPLICATION_HANDLES_OPEN | G_APPLICATION_DEFAULT_FLAGS);

  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  g_signal_connect(app, "open", G_CALLBACK(on_app_open), NULL);
  int status = g_application_run(G_APPLICATION(app), argc, argv);
  AppState *st = g_object_get_data(G_OBJECT(app), "app-state");
  if (st)
    app_state_free(st);
  g_object_unref(app);
  return status;
}
