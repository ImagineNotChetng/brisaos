#ifndef BRISA_DESKTOP_APP_REGISTRY_HPP
#define BRISA_DESKTOP_APP_REGISTRY_HPP

#include "base.hpp"

#include <stddef.h>

namespace desktop {

/* Metadata parsed from a BrisaOS .app descriptor file. */
struct AppDescriptor {
    ui::String id;
    ui::String name;
    ui::String name_es;
    ui::String icon_name;
    ui::String exec_cmd;
    ui::String app_id;
    ui::String category;
    ui::Vec<ui::String> mime_types;
    ui::Vec<ui::String> extensions;
    bool pinned = false;
    bool desktop_icon = false;
    bool no_display = false;

    const char *localized_name(const char *lang_code) const;
    bool handles_mime(const char *mime) const;
    bool handles_extension(const char *ext) const;

    /* Expands %f/%u placeholders with a shell-quoted path (or returns exec_cmd when empty). */
    ui::String format_exec(const char *file_path = nullptr) const;
};

/* Scans .app descriptor directories and provides lookup by id, app_id, file type, and search. */
class AppRegistry {
  public:
    AppRegistry() = default;

    void clear() { apps_.clear(); }

    /* Parses a single .app INI-style file into out. Returns false if required fields missing. */
    static bool parse_file(const char *path, AppDescriptor *out);

    /* Loads all *.app files in dir_path (sorted by filename). Overrides matching IDs. */
    size_t load_directory(const char *dir_path);

    /* Loads system (/usr/share/apps or share/apps) and user ($HOME/.local/share/apps) dirs. */
    size_t load_defaults();

    void register_app(AppDescriptor app);
    bool apply_desktop_icon_override(const char *id, bool enabled);

    size_t count() const { return apps_.size(); }
    const ui::Vec<AppDescriptor> &apps() const { return apps_; }

    const AppDescriptor *find_by_id(const char *id) const;
    const AppDescriptor *find_by_app_id(const char *app_id) const;
    const AppDescriptor *find_for_mime(const char *mime_type) const;
    const AppDescriptor *find_for_file(const char *file_path) const;

    /* Case-insensitive search across name, localized name, id, category, and command. */
    void search(const char *query, const char *lang_code,
                ui::Vec<const AppDescriptor *> &out) const;

  private:
    ui::Vec<AppDescriptor> apps_;
};

} // namespace desktop

#endif
