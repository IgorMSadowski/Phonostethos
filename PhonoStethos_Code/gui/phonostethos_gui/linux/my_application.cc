/**
 * my_application.cc - hosts the Dart dashboard inside a Linux GTK application.
 *
 * CONNECTIONS: my_application.h declares MyApplication; my_application.cc implements window/lifecycle callbacks. linux/main.cc starts this runner. The application behavior and TCP client are in lib/main.dart, not in the GTK runner.
 *
 * FUNCTIONS:
 * - my_application_activate(): provide the GTK/Flutter runner callback my_application_activate.
 * - my_application_local_command_line(): provide the GTK/Flutter runner callback my_application_local_command_line.
 * - my_application_startup(): provide the GTK/Flutter runner callback my_application_startup.
 * - my_application_shutdown(): provide the GTK/Flutter runner callback my_application_shutdown.
 * - my_application_dispose(): provide the GTK/Flutter runner callback my_application_dispose.
 * - my_application_class_init(): provide the GTK/Flutter runner callback my_application_class_init.
 * - my_application_init(): provide the GTK/Flutter runner callback my_application_init.
 * - my_application_new(): provide the GTK/Flutter runner callback my_application_new.
 */

// API DOCUMENTATION FOR THIS FILE:
// GTK 3 application/window APIs used by the Linux desktop runner:
// https://docs.gtk.org/gtk3/
// GObject type registration, ownership and lifecycle:
// https://docs.gtk.org/gobject/
// GApplication registration, activation and process lifecycle:
// https://docs.gtk.org/gio/class.Application.html
// Flutter Linux embedder: project/view creation and plugin registration:
// https://api.flutter.dev/linux-embedder/
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include the GTK application type implemented by my_application.cc.
#include "my_application.h"

// Include the Flutter Linux engine/view API hosted by GTK.
#include <flutter_linux/flutter_linux.h>
// Compile this section only when the preprocessor condition holds.
#ifdef GDK_WINDOWING_X11
// Include X11 window-manager checks in the Linux desktop runner.
#include <gdk/gdkx.h>
// End this conditional compilation section.
#endif

// Include the generated registration entry point for installed Flutter plugins.
#include "flutter/generated_plugin_registrant.h"

// Group the related fields in one plain data record.
struct _MyApplication {
  // Declare parent instance for this operation.
  GtkApplication parent_instance;
  // Declare dart entrypoint arguments for this operation.
  char** dart_entrypoint_arguments;
};

// Declare/register the GTK application type using the framework macro.
G_DEFINE_TYPE(MyApplication, my_application, GTK_TYPE_APPLICATION)

// Implements GApplication::activate.
static void my_application_activate(GApplication* application) {
  // Initialize self to MY_APPLICATION(application).
  MyApplication* self = MY_APPLICATION(application);
  // Call GTK_WINDOW with the arguments shown here.
  GtkWindow* window =
      GTK_WINDOW(gtk_application_window_new(GTK_APPLICATION(application)));

  // Use a header bar when running in GNOME as this is the common style used
  // by applications and is the setup most users will be using (e.g. Ubuntu
  // desktop).
  // If running on X and not using GNOME then just use a traditional title bar
  // in case the window manager does more exotic layout, e.g. tiling.
  // If running on Wayland assume the header bar will work (may need changing
  // if future cases occur).
  // Initialize use header bar to TRUE.
  gboolean use_header_bar = TRUE;
// Compile this section only when the preprocessor condition holds.
#ifdef GDK_WINDOWING_X11
  // Initialize screen to gtk_window_get_screen(window).
  GdkScreen* screen = gtk_window_get_screen(window);
  // Test the condition GDK_IS_X11_SCREEN(screen).
  if (GDK_IS_X11_SCREEN(screen)) {
    // Initialize wm name to gdk_x11_screen_get_window_manager_name(screen).
    const gchar* wm_name = gdk_x11_screen_get_window_manager_name(screen);
    // Test the condition g_strcmp0(wm_name, "GNOME Shell") != 0.
    if (g_strcmp0(wm_name, "GNOME Shell") != 0) {
      // Set use header bar to FALSE.
      use_header_bar = FALSE;
    }
  }
// End this conditional compilation section.
#endif
  // Test the condition use_header_bar.
  if (use_header_bar) {
    // Initialize header bar to GTK_HEADER_BAR(gtk_header_bar_new()).
    GtkHeaderBar* header_bar = GTK_HEADER_BAR(gtk_header_bar_new());
    // Call gtk_widget_show with the arguments shown here.
    gtk_widget_show(GTK_WIDGET(header_bar));
    // Call gtk_header_bar_set_title with the arguments shown here.
    gtk_header_bar_set_title(header_bar, "phonostethos");
    // Call gtk_header_bar_set_show_close_button with the arguments shown here.
    gtk_header_bar_set_show_close_button(header_bar, TRUE);
    // Call gtk_window_set_titlebar with the arguments shown here.
    gtk_window_set_titlebar(window, GTK_WIDGET(header_bar));
  // Follow the alternative path when the previous condition is false.
  } else {
    // Call gtk_window_set_title with the arguments shown here.
    gtk_window_set_title(window, "phonostethos");
  }

  // Call gtk_window_set_default_size with the arguments shown here.
  gtk_window_set_default_size(window, 1280, 720);
  // Call gtk_widget_show with the arguments shown here.
  gtk_widget_show(GTK_WIDGET(window));

  // Call g_autoptr with the arguments shown here.
  g_autoptr(FlDartProject) project = fl_dart_project_new();
  // Call fl_dart_project_set_dart_entrypoint_arguments with the arguments shown here.
  fl_dart_project_set_dart_entrypoint_arguments(project, self->dart_entrypoint_arguments);

  // Initialize view to fl_view_new(project).
  FlView* view = fl_view_new(project);
  // Call gtk_widget_show with the arguments shown here.
  gtk_widget_show(GTK_WIDGET(view));
  // Call gtk_container_add with the arguments shown here.
  gtk_container_add(GTK_CONTAINER(window), GTK_WIDGET(view));

  // Call fl_register_plugins with the arguments shown here.
  fl_register_plugins(FL_PLUGIN_REGISTRY(view));

  // Call gtk_widget_grab_focus with the arguments shown here.
  gtk_widget_grab_focus(GTK_WIDGET(view));
}

// Implements GApplication::local_command_line.
static gboolean my_application_local_command_line(GApplication* application, gchar*** arguments, int* exit_status) {
  // Initialize self to MY_APPLICATION(application).
  MyApplication* self = MY_APPLICATION(application);
  // Strip out the first argument as it is the binary name.
  // Set self->dart entrypoint arguments to g_strdupv(*arguments + 1).
  self->dart_entrypoint_arguments = g_strdupv(*arguments + 1);

  // Call g_autoptr with the arguments shown here.
  g_autoptr(GError) error = nullptr;
  // Test the condition !g_application_register(application, nullptr, &error).
  if (!g_application_register(application, nullptr, &error)) {
     // Call g_warning with the arguments shown here.
     g_warning("Failed to register: %s", error->message);
     // Complete this expression or declaration.
     *exit_status = 1;
     // Return TRUE to the caller.
     return TRUE;
  }

  // Call g_application_activate with the arguments shown here.
  g_application_activate(application);
  // Complete this expression or declaration.
  *exit_status = 0;

  // Return TRUE to the caller.
  return TRUE;
}

// Implements GApplication::startup.
static void my_application_startup(GApplication* application) {
  //MyApplication* self = MY_APPLICATION(object);

  // Perform any actions required at application startup.

  // Call G_APPLICATION_CLASS with the arguments shown here.
  G_APPLICATION_CLASS(my_application_parent_class)->startup(application);
}

// Implements GApplication::shutdown.
static void my_application_shutdown(GApplication* application) {
  //MyApplication* self = MY_APPLICATION(object);

  // Perform any actions required at application shutdown.
/* API: shutdown
 * Documentation: https://man7.org/linux/man-pages/man2/shutdown.2.html
 * Disable the selected directions of a connected socket to interrupt/finish transport work. The descriptor still needs close afterward.
 */

  // Call G_APPLICATION_CLASS with the arguments shown here.
  G_APPLICATION_CLASS(my_application_parent_class)->shutdown(application);
}

// Implements GObject::dispose.
static void my_application_dispose(GObject* object) {
  // Initialize self to MY_APPLICATION(object).
  MyApplication* self = MY_APPLICATION(object);
  // Call g_clear_pointer with the arguments shown here.
  g_clear_pointer(&self->dart_entrypoint_arguments, g_strfreev);
  // Call G_OBJECT_CLASS with the arguments shown here.
  G_OBJECT_CLASS(my_application_parent_class)->dispose(object);
}

static void my_application_class_init(MyApplicationClass* klass) {
  // Call G_APPLICATION_CLASS with the arguments shown here.
  G_APPLICATION_CLASS(klass)->activate = my_application_activate;
  // Call G_APPLICATION_CLASS with the arguments shown here.
  G_APPLICATION_CLASS(klass)->local_command_line = my_application_local_command_line;
  // Call G_APPLICATION_CLASS with the arguments shown here.
  G_APPLICATION_CLASS(klass)->startup = my_application_startup;
  // Call G_APPLICATION_CLASS with the arguments shown here.
  G_APPLICATION_CLASS(klass)->shutdown = my_application_shutdown;
  // Call G_OBJECT_CLASS with the arguments shown here.
  G_OBJECT_CLASS(klass)->dispose = my_application_dispose;
}

static void my_application_init(MyApplication* self) {}

MyApplication* my_application_new() {
  // Return MY_APPLICATION(g_object_new(my_application_get_type(), to the caller.
  return MY_APPLICATION(g_object_new(my_application_get_type(),
                                     "application-id", APPLICATION_ID,
                                     "flags", G_APPLICATION_NON_UNIQUE,
                                     nullptr));
}
