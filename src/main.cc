// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "application.h"

#include <clocale>

#include <glib-unix.h>
#include <glib/gi18n.h>

#ifndef PROJECTEUR_LOCALEDIR
#define PROJECTEUR_LOCALEDIR "/usr/share/locale"
#endif

int main(int argc, char* argv[])
{
  std::setlocale(LC_ALL, "");
  bindtextdomain(GETTEXT_PACKAGE, PROJECTEUR_LOCALEDIR);
  bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
  textdomain(GETTEXT_PACKAGE);

  const auto app = projecteur::Application::create();

  // Quit cleanly on Ctrl+C / SIGTERM, so grabbed devices are released.
  const auto quit = +[](gpointer data) -> gboolean {
    static_cast<projecteur::Application*>(data)->quit();
    return G_SOURCE_CONTINUE;
  };
  g_unix_signal_add(SIGINT, quit, app.get());
  g_unix_signal_add(SIGTERM, quit, app.get());

  return app->run(argc, argv);
}
