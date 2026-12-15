#include "app_registry.hpp"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

namespace desktop {

namespace {

char to_lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool str_eq_ci(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (to_lower_ascii(*a) != to_lower_ascii(*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

bool str_contains_ci(const char *haystack, const char *needle) {
    if (!needle || !needle[0]) {
        return true;
    }
    if (!haystack || !haystack[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && to_lower_ascii(p[i]) == to_lower_ascii(needle[i])) {
            i++;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

char *trim_inplace(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' ||
                       s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    return s;
}

bool parse_bool(const char *v) {
    return str_eq_ci(v, "true") || str_eq_ci(v, "1") || str_eq_ci(v, "yes");
}

void split_list(const char *val, ui::Vec<ui::String> &out, bool strip_leading_dot) {
    out.clear();
    if (!val || !val[0]) {
        return;
    }
    const char *p = val;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';') {
            p++;
        }
        if (!*p) {
            break;
        }
        const char *start = p;
        while (*p && *p != ',' && *p != ';') {
            p++;
        }
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
            end--;
        }
        if (strip_leading_dot && start < end && *start == '.') {
            start++;
        }
        if (end > start) {
            ui::String tok;
            tok.assign(start, static_cast<size_t>(end - start));
            out.push_back(ui::move(tok));
        }
    }
}

ui::String shell_quote(const char *s) {
    ui::String out("'");
    if (s) {
        for (const char *p = s; *p; p++) {
            if (*p == '\'') {
                out.append("'\\''");
            } else {
                out.push_back(*p);
            }
        }
    }
    out.push_back('\'');
    return out;
}

bool ends_with(const char *s, const char *suffix) {
    if (!s || !suffix) {
        return false;
    }
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    return slen >= suflen && strcmp(s + slen - suflen, suffix) == 0;
}

} // namespace

const char *AppDescriptor::localized_name(const char *lang_code) const {
    if (lang_code && (lang_code[0] == 'e' || lang_code[0] == 'E') &&
        (lang_code[1] == 's' || lang_code[1] == 'S') && !name_es.empty()) {
        return name_es.c_str();
    }
    return name.c_str();
}

bool AppDescriptor::handles_mime(const char *mime) const {
    if (!mime || !mime[0]) {
        return false;
    }
    for (size_t i = 0; i < mime_types.size(); i++) {
        if (str_eq_ci(mime_types[i].c_str(), mime)) {
            return true;
        }
    }
    return false;
}

bool AppDescriptor::handles_extension(const char *ext) const {
    if (!ext || !ext[0]) {
        return false;
    }
    if (*ext == '.') {
        ext++;
    }
    if (!*ext) {
        return false;
    }
    for (size_t i = 0; i < extensions.size(); i++) {
        if (str_eq_ci(extensions[i].c_str(), ext)) {
            return true;
        }
    }
    return false;
}

ui::String AppDescriptor::format_exec(const char *file_path) const {
    const char *src = exec_cmd.c_str();
    bool has_file = (file_path && file_path[0] != '\0');
    ui::String quoted = has_file ? shell_quote(file_path) : ui::String("");

    ui::String out;
    bool replaced = false;
    for (size_t i = 0; src[i] != '\0'; i++) {
        if (src[i] == '%' && (src[i + 1] == 'f' || src[i + 1] == 'u')) {
            if (has_file) {
                out.append(quoted.c_str(), quoted.size());
            } else if (!out.empty() && out[out.size() - 1] == ' ') {
                out.erase(out.size() - 1, 1);
            }
            replaced = true;
            i++;
        } else {
            out.push_back(src[i]);
        }
    }
    if (has_file && !replaced) {
        if (!out.empty() && out[out.size() - 1] != ' ') {
            out.push_back(' ');
        }
        out.append(quoted.c_str(), quoted.size());
    }
    while (!out.empty() && out[out.size() - 1] == ' ') {
        out.erase(out.size() - 1, 1);
    }
    return out;
}

bool AppRegistry::parse_file(const char *path, AppDescriptor *out) {
    if (!path || !path[0] || !out) {
        return false;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }

    AppDescriptor desc;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *p = trim_inplace(line);
        if (*p == '\0' || *p == '#' || *p == ';' || *p == '[') {
            continue;
        }
        char *eq = strchr(p, '=');
        if (!eq) {
            continue;
        }
        *eq = '\0';
        char *k = trim_inplace(p);
        char *v = trim_inplace(eq + 1);

        if (str_eq_ci(k, "id")) {
            desc.id.assign(v);
        } else if (str_eq_ci(k, "name")) {
            desc.name.assign(v);
        } else if (str_eq_ci(k, "name_es")) {
            desc.name_es.assign(v);
        } else if (str_eq_ci(k, "icon")) {
            desc.icon_name.assign(v);
        } else if (str_eq_ci(k, "exec")) {
            desc.exec_cmd.assign(v);
        } else if (str_eq_ci(k, "app_id")) {
            desc.app_id.assign(v);
        } else if (str_eq_ci(k, "category")) {
            desc.category.assign(v);
        } else if (str_eq_ci(k, "mime_types")) {
            split_list(v, desc.mime_types, false);
        } else if (str_eq_ci(k, "extensions")) {
            split_list(v, desc.extensions, true);
        } else if (str_eq_ci(k, "pinned")) {
            desc.pinned = parse_bool(v);
        } else if (str_eq_ci(k, "desktop_icon")) {
            desc.desktop_icon = parse_bool(v);
        } else if (str_eq_ci(k, "no_display")) {
            desc.no_display = parse_bool(v);
        }
    }
    fclose(f);

    if (desc.id.empty()) {
        /* Derive fallback ID from filename without directory or .app extension. */
        const char *slash = strrchr(path, '/');
        const char *base = slash ? slash + 1 : path;
        size_t blen = strlen(base);
        if (blen > 4 && strcmp(base + blen - 4, ".app") == 0) {
            blen -= 4;
        }
        desc.id.assign(base, blen);
    }
    /* Reject path-traversal or malformed IDs so .app IDs cannot escape app dirs. */
    {
        const char *id = desc.id.c_str();
        unsigned char first = static_cast<unsigned char>(id[0]);
        bool ok_id = isalnum(first) != 0;
        size_t ilen = 0;
        for (; ok_id && id[ilen]; ilen++) {
            if (ilen >= 64) {
                ok_id = false;
                break;
            }
            unsigned char c = static_cast<unsigned char>(id[ilen]);
            if (!(isalnum(c) || c == '.' || c == '_' || c == '-') ||
                (c == '.' && id[ilen + 1] == '.')) {
                ok_id = false;
                break;
            }
        }
        if (!ok_id) {
            return false;
        }
    }
    if (desc.name.empty() || desc.exec_cmd.empty()) {
        return false;
    }
    if (desc.icon_name.empty()) {
        desc.icon_name.assign("apps");
    }
    *out = ui::move(desc);
    return true;
}

void AppRegistry::register_app(AppDescriptor app) {
    if (app.id.empty() || app.name.empty()) {
        return;
    }
    for (size_t i = 0; i < apps_.size(); i++) {
        if (strcmp(apps_[i].id.c_str(), app.id.c_str()) == 0) {
            apps_[i] = ui::move(app);
            return;
        }
    }
    apps_.push_back(ui::move(app));
}

bool AppRegistry::apply_desktop_icon_override(const char *id, bool enabled) {
    if (!id || !id[0]) {
        return false;
    }
    for (size_t i = 0; i < apps_.size(); i++) {
        if (strcmp(apps_[i].id.c_str(), id) == 0) {
            if (apps_[i].desktop_icon != enabled) {
                apps_[i].desktop_icon = enabled;
                return true;
            }
            return false;
        }
    }
    return false;
}

size_t AppRegistry::load_directory(const char *dir_path) {
    if (!dir_path || !dir_path[0]) {
        return 0;
    }
    DIR *dir = opendir(dir_path);
    if (!dir) {
        return 0;
    }
    ui::Vec<ui::String> files;
    struct dirent *ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        if (ent->d_name[0] == '.' || !ends_with(ent->d_name, ".app")) {
            continue;
        }
        files.push_back(ui::String(ent->d_name));
    }
    closedir(dir);

    /* Sort filenames deterministically for reproducible desktop & pinned order. */
    for (size_t i = 1; i < files.size(); i++) {
        ui::String key = ui::move(files[i]);
        size_t j = i;
        while (j > 0 && strcmp(key.c_str(), files[j - 1].c_str()) < 0) {
            files[j] = ui::move(files[j - 1]);
            j--;
        }
        files[j] = ui::move(key);
    }

    size_t loaded = 0;
    for (size_t i = 0; i < files.size(); i++) {
        ui::String full = ui::String::format("%s/%s", dir_path, files[i].c_str());
        AppDescriptor desc;
        if (parse_file(full.c_str(), &desc)) {
            register_app(ui::move(desc));
            loaded++;
        }
    }
    return loaded;
}

size_t AppRegistry::load_defaults() {
    clear();
    size_t n = load_directory("/usr/share/apps");
    if (n == 0) {
        n += load_directory("share/apps");
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        ui::String user_dir = ui::String::format("%s/.local/share/apps", home);
        n += load_directory(user_dir.c_str());
    }
    if (apps_.empty()) {
        /* Fallback defaults when running without /usr/share/apps mounted. */
        AppDescriptor term;
        term.id = "terminal";
        term.name = "Terminal";
        term.name_es = "Terminal";
        term.icon_name = "app-terminal";
        term.exec_cmd = "/bin/havoc /bin/sh";
        term.app_id = "havoc";
        term.category = "System";
        term.pinned = true;
        term.desktop_icon = true;
        register_app(ui::move(term));

        AppDescriptor gal;
        gal.id = "ui-gallery";
        gal.name = "Widget Gallery";
        gal.name_es = "Galería de UI";
        gal.icon_name = "app-gallery";
        gal.exec_cmd = "/bin/ui-gallery";
        gal.app_id = "org.brisa.ui-gallery";
        gal.category = "Utilities";
        gal.pinned = true;
        gal.desktop_icon = true;
        register_app(ui::move(gal));
        n = apps_.size();
    }
    return n;
}

const AppDescriptor *AppRegistry::find_by_id(const char *id) const {
    if (!id || !id[0]) {
        return nullptr;
    }
    for (size_t i = 0; i < apps_.size(); i++) {
        if (strcmp(apps_[i].id.c_str(), id) == 0) {
            return &apps_[i];
        }
    }
    return nullptr;
}

const AppDescriptor *AppRegistry::find_by_app_id(const char *app_id) const {
    if (!app_id || !app_id[0]) {
        return nullptr;
    }
    for (size_t i = 0; i < apps_.size(); i++) {
        if (str_eq_ci(apps_[i].app_id.c_str(), app_id) || str_eq_ci(apps_[i].id.c_str(), app_id)) {
            return &apps_[i];
        }
    }
    return nullptr;
}

const AppDescriptor *AppRegistry::find_for_mime(const char *mime_type) const {
    if (!mime_type || !mime_type[0]) {
        return nullptr;
    }
    for (size_t i = 0; i < apps_.size(); i++) {
        if (apps_[i].handles_mime(mime_type)) {
            return &apps_[i];
        }
    }
    return nullptr;
}

const AppDescriptor *AppRegistry::find_for_file(const char *file_path) const {
    if (!file_path || !file_path[0]) {
        return nullptr;
    }
    struct stat st;
    if (stat(file_path, &st) == 0 && S_ISDIR(st.st_mode)) {
        return find_for_mime("inode/directory");
    }
    const char *slash = strrchr(file_path, '/');
    const char *base = slash ? slash + 1 : file_path;
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base || dot[1] == '\0') {
        return nullptr;
    }
    const char *ext = dot + 1;
    for (size_t i = 0; i < apps_.size(); i++) {
        if (apps_[i].handles_extension(ext)) {
            return &apps_[i];
        }
    }
    return nullptr;
}

void AppRegistry::search(const char *query, const char *lang_code,
                         ui::Vec<const AppDescriptor *> &out) const {
    out.clear();
    for (size_t i = 0; i < apps_.size(); i++) {
        const AppDescriptor &a = apps_[i];
        if (a.no_display) {
            continue;
        }
        if (!query || !query[0] || str_contains_ci(a.localized_name(lang_code), query) ||
            str_contains_ci(a.name.c_str(), query) || str_contains_ci(a.id.c_str(), query) ||
            str_contains_ci(a.category.c_str(), query) ||
            str_contains_ci(a.exec_cmd.c_str(), query)) {
            out.push_back(&a);
        }
    }
}

} // namespace desktop
