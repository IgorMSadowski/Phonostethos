/**
 * main.cc - starts the Linux GTK/Flutter desktop runner.
 *
 * CONNECTIONS: The server creates SystemController from runtime options and runs th_Main; the GUI runner starts MyApplication, which embeds the Flutter view and executes lib/main.dart.
 *
 * FUNCTIONS:
 * - main(): start the program and hand execution to the application controller or GUI framework.
 */



// Include the GTK application type implemented by my_application.cc.
#include "my_application.h"

// Start the program and hand execution to the application controller or GUI framework.
int main(int argc, char** argv) {
  // Call g_autoptr with the arguments shown here.
  g_autoptr(MyApplication) app = my_application_new();
  // Return g_application_run(G_APPLICATION(app), argc, argv) to the caller.
  return g_application_run(G_APPLICATION(app), argc, argv);
}
