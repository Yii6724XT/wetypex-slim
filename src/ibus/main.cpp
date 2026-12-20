#include "engine_manager.hpp"
#include "ibus_engine.hpp"
#include <csignal>
#include <cstdio>
#include <glib-unix.h>
#include <ibus.h>

namespace {

gboolean onTerminate(gpointer) {
  ibus_quit();
  return G_SOURCE_REMOVE;
}

void onBusDisconnected(IBusBus *, gpointer) { ibus_quit(); }

} // namespace

int main(int argc, char **argv) {
  gboolean ibusMode = FALSE;
  GOptionEntry entries[] = {
      {"ibus", 'i', 0, G_OPTION_ARG_NONE, &ibusMode,
       "Launched by ibus-daemon", nullptr},
      {nullptr, 0, 0, G_OPTION_ARG_NONE, nullptr, nullptr, nullptr},
  };

  GError *error = nullptr;
  GOptionContext *ctx = g_option_context_new("- WeTypeX IBus engine");
  g_option_context_add_main_entries(ctx, entries, nullptr);
  if (!g_option_context_parse(ctx, &argc, &argv, &error)) {
    fprintf(stderr, "Option parsing failed: %s\n", error->message);
    g_error_free(error);
    g_option_context_free(ctx);
    return 1;
  }
  g_option_context_free(ctx);

  ibus_init();

  IBusBus *bus = ibus_bus_new();
  if (!ibus_bus_is_connected(bus)) {
    fprintf(stderr, "Cannot connect to IBus daemon.\n");
    g_object_unref(bus);
    return 1;
  }
  g_signal_connect(bus, "disconnected", G_CALLBACK(onBusDisconnected), nullptr);

  IBusFactory *factory = ibus_factory_new(ibus_bus_get_connection(bus));
  ibus_factory_add_engine(factory, "wetypex", WETYPE_TYPE_IBUS_ENGINE);

  if (ibusMode) {
    ibus_bus_request_name(bus, "org.freedesktop.IBus.WeTypeX", 0);
  } else {
    IBusComponent *component = ibus_component_new(
        "org.freedesktop.IBus.WeTypeX", "WeTypeX Input Method Component",
        WETYPE_VERSION, "MIT", "WeTypeX maintainers", "https://github.com/",
        "", "wetypex-slim");
    ibus_component_add_engine(
        component,
        ibus_engine_desc_new("wetypex", "WeTypeX",
                             "WeTypeX Chinese input method (WeType engine)",
                             "zh_CN", "MIT", "WeTypeX maintainers",
                             "wetypex-slim", "us"));
    ibus_bus_register_component(bus, component);
    g_object_unref(component);
  }

  g_unix_signal_add(SIGINT, onTerminate, nullptr);
  g_unix_signal_add(SIGTERM, onTerminate, nullptr);

  wetypex::ibus_frontend::EngineManager::instance();
  ibus_main();
  wetypex::ibus_frontend::EngineManager::shutdown();

  g_object_unref(factory);
  g_object_unref(bus);
  return 0;
}
