#include "../../../fade.h"
#include "app/application.h"

#include "app/application-pages.h"
#include "app/application-window-access.h"

#include "app/application-private.h"
#include "sidebar/sidebar-window.h"

void
application_show_sidebar(Application *self)
{
  GtkWindow *window;

  g_return_if_fail(IS_APPLICATION(self));

  window = application_ensure_window(self);
  if (window) {
    sidebar_window_set_target_output(window, self->target_output_name);
    if (self->refresh_dirty)
      application_refresh_now(self);
    side_display(GTK_WIDGET(window),TRUE);
  }
}

void
application_hide_sidebar(Application *self)
{
  GtkWindow *window = NULL;

  g_return_if_fail(IS_APPLICATION(self));

  window = application_window(self);
  if (window)
    side_display(GTK_WIDGET(window),FALSE);
}

void
application_toggle_sidebar(Application *self)
{
  GtkWindow *window;

  g_return_if_fail(IS_APPLICATION(self));

  window = application_ensure_window(self);
  if (!window)
    return;

  SideFade *f=g_object_get_data(G_OBJECT(window),"side-fade");
  if (f ? f->show : gtk_widget_get_visible(GTK_WIDGET(window)))
    application_hide_sidebar(self);
  else
    application_show_sidebar(self);
}
