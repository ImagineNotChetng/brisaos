#include "i18n.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace ui {

namespace {

I18nManager *g_i18n = nullptr;

bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

String unescape_value(const char *s, size_t len) {
    String out;
    out.reserve(len);
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\\' && i + 1 < len) {
            char next = s[i + 1];
            if (next == 'n') {
                out.push_back('\n');
                i++;
                continue;
            }
            if (next == 't') {
                out.push_back('\t');
                i++;
                continue;
            }
            if (next == '\\') {
                out.push_back('\\');
                i++;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

} // namespace

/* ---------------- StringTable ---------------- */

bool StringTable::set(const char *key, const char *value) {
    if (!key || *key == '\0') {
        return false;
    }
    for (size_t i = 0; i < entries_.size(); i++) {
        if (entries_[i].key == key) {
            entries_[i].value = value ? value : "";
            return true;
        }
    }
    return entries_.push_back(Entry{String(key), String(value ? value : "")});
}

const char *StringTable::find(const char *key) const {
    if (!key) {
        return nullptr;
    }
    for (size_t i = 0; i < entries_.size(); i++) {
        if (entries_[i].key == key) {
            return entries_[i].value.c_str();
        }
    }
    return nullptr;
}

bool StringTable::load_text(const char *data, size_t len) {
    if (!data) {
        return false;
    }
    size_t pos = 0;
    /* Skip optional UTF-8 BOM. */
    if (len >= 3 && static_cast<uint8_t>(data[0]) == 0xefu &&
        static_cast<uint8_t>(data[1]) == 0xbbu && static_cast<uint8_t>(data[2]) == 0xbfu) {
        pos = 3;
    }
    while (pos < len) {
        size_t line_start = pos;
        while (pos < len && data[pos] != '\n') {
            pos++;
        }
        size_t line_end = pos;
        if (pos < len && data[pos] == '\n') {
            pos++;
        }

        while (line_start < line_end && is_space(data[line_start])) {
            line_start++;
        }
        while (line_end > line_start && is_space(data[line_end - 1])) {
            line_end--;
        }
        if (line_start >= line_end || data[line_start] == '#') {
            continue;
        }

        size_t eq = line_start;
        while (eq < line_end && data[eq] != '=') {
            eq++;
        }
        if (eq >= line_end) {
            continue;
        }

        size_t key_end = eq;
        while (key_end > line_start && is_space(data[key_end - 1])) {
            key_end--;
        }
        size_t val_start = eq + 1;
        while (val_start < line_end && is_space(data[val_start])) {
            val_start++;
        }
        if (key_end <= line_start) {
            continue;
        }
        String key(data + line_start, key_end - line_start);
        String val = unescape_value(data + val_start, line_end - val_start);
        set(key.c_str(), val.c_str());
    }
    return true;
}

bool StringTable::load_file(const char *path) {
    if (!path) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long sz = ftell(f);
    if (sz < 0 || sz > 1024 * 1024) {
        fclose(f);
        return false;
    }
    rewind(f);
    char *buf = static_cast<char *>(malloc(static_cast<size_t>(sz) + 1u));
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t n = fread(buf, 1, static_cast<size_t>(sz), f);
    fclose(f);
    buf[n] = '\0';
    bool ok = load_text(buf, n);
    free(buf);
    return ok;
}

/* ---------------- I18nManager ---------------- */

I18nManager::I18nManager() : initialized_(false), current_locale_("en") {}

String I18nManager::normalize_locale(const char *raw) {
    if (!raw || *raw == '\0') {
        return String("en");
    }
    /* Extract leading ASCII alphabetic language tag (e.g. "es_AR.UTF-8" -> "es"). */
    char tag[8];
    size_t n = 0;
    for (size_t i = 0; raw[i] != '\0' && n + 1 < sizeof(tag); i++) {
        char c = raw[i];
        if (c == '_' || c == '-' || c == '.' || c == '@' || c == ':') {
            break;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
            tag[n++] = ascii_lower(c);
        } else {
            break;
        }
    }
    tag[n] = '\0';
    if (n == 0 || strcmp(tag, "c") == 0 || strcmp(tag, "posix") == 0) {
        return String("en");
    }
    return String(tag);
}

String I18nManager::detect_system_locale() {
    const char *env = getenv("LC_ALL");
    if (!env || !*env) env = getenv("LC_MESSAGES");
    if (!env || !*env) env = getenv("LANG");
    return normalize_locale(env);
}

void I18nManager::merge_extra_dirs(const char *lang, StringTable *dst, bool *loaded_any) const {
    if (!lang || !*lang || !dst) {
        return;
    }
    for (size_t i = 0; i < extra_dirs_.size(); i++) {
        String p = String::format("%s/%s.lang", extra_dirs_[i].c_str(), lang);
        StringTable tmp;
        if (tmp.load_file(p.c_str())) {
            for (size_t j = 0; j < tmp.size(); j++) {
                dst->set(tmp.key_at(j).c_str(), tmp.value_at(j).c_str());
            }
            if (loaded_any) {
                *loaded_any = true;
            }
        }
    }
}

void I18nManager::add_catalog_dir(const char *dir) {
    if (!dir || !*dir) {
        return;
    }
    for (size_t i = 0; i < extra_dirs_.size(); i++) {
        if (extra_dirs_[i] == dir) {
            return;
        }
    }
    extra_dirs_.push_back(String(dir));
    if (initialized_) {
        String en_p = String::format("%s/en.lang", dir);
        StringTable en_tmp;
        if (en_tmp.load_file(en_p.c_str())) {
            for (size_t j = 0; j < en_tmp.size(); j++) {
                fallback_.set(en_tmp.key_at(j).c_str(), en_tmp.value_at(j).c_str());
            }
        }
        if (current_locale_ != "en") {
            String cur_p = String::format("%s/%s.lang", dir, current_locale_.c_str());
            StringTable cur_tmp;
            if (cur_tmp.load_file(cur_p.c_str())) {
                for (size_t j = 0; j < cur_tmp.size(); j++) {
                    active_.set(cur_tmp.key_at(j).c_str(), cur_tmp.value_at(j).c_str());
                }
            }
        }
    }
}

bool I18nManager::load_catalog_for(const char *lang, StringTable *dst) const {
    if (!lang || !*lang || !dst) {
        return false;
    }
    if (strchr(lang, '/') || strchr(lang, '\\') || strstr(lang, "..")) {
        return false;
    }
    dst->clear();
    bool loaded = false;
    String sys_path = String::format("/usr/share/locale/%s.lang", lang);
    if (dst->load_file(sys_path.c_str())) {
        loaded = true;
    } else {
        String repo_path = String::format("share/locale/%s.lang", lang);
        if (dst->load_file(repo_path.c_str())) {
            loaded = true;
        }
    }
    merge_extra_dirs(lang, dst, &loaded);
    return loaded;
}

void I18nManager::ensure_initialized() const {
    if (initialized_) {
        return;
    }
    initialized_ = true;
    load_catalog_for("en", &fallback_);
    String detected = detect_system_locale();
    if (detected == "en") {
        current_locale_ = "en";
        active_.clear();
    } else if (load_catalog_for(detected.c_str(), &active_)) {
        current_locale_ = detected;
    } else {
        current_locale_ = "en";
        active_.clear();
    }
}

bool I18nManager::set_locale(const char *locale_name) {
    ensure_initialized();
    String norm = normalize_locale(locale_name);
    if (norm == "en") {
        current_locale_ = "en";
        active_.clear();
        if (on_locale_changed) {
            on_locale_changed("en");
        }
        return true;
    }
    StringTable loaded;
    if (!load_catalog_for(norm.c_str(), &loaded)) {
        return false;
    }
    active_ = ui::move(loaded);
    current_locale_ = norm;
    if (on_locale_changed) {
        on_locale_changed(current_locale_.c_str());
    }
    return true;
}

const char *I18nManager::tr(const char *key) const {
    if (!key) {
        return "";
    }
    ensure_initialized();
    const char *hit = active_.find(key);
    if (hit) {
        return hit;
    }
    hit = fallback_.find(key);
    if (hit) {
        return hit;
    }
    return key;
}

String I18nManager::tr_fmt(const char *key, const char *arg0, const char *arg1,
                           const char *arg2) const {
    const char *tmpl = tr(key);
    const char *args[3] = {arg0 ? arg0 : "", arg1 ? arg1 : "", arg2 ? arg2 : ""};
    String out;
    size_t len = strlen(tmpl);
    out.reserve(len + 16);
    for (size_t i = 0; i < len; i++) {
        if (tmpl[i] == '{' && i + 2 < len && tmpl[i + 2] == '}' && tmpl[i + 1] >= '0' &&
            tmpl[i + 1] <= '2') {
            int idx = tmpl[i + 1] - '0';
            out.append(args[idx]);
            i += 2;
            continue;
        }
        out.push_back(tmpl[i]);
    }
    return out;
}

String I18nManager::tr_plural(const char *one_key, const char *other_key, int64_t count) const {
    String num = String::format("%lld", static_cast<long long>(count));
    return tr_fmt(count == 1 ? one_key : other_key, num.c_str());
}

I18nManager &i18n() {
    if (!g_i18n) {
        g_i18n = new I18nManager();
    }
    return *g_i18n;
}

const char *tr(const char *key) {
    return i18n().tr(key);
}

String tr_fmt(const char *key, const char *arg0, const char *arg1, const char *arg2) {
    return i18n().tr_fmt(key, arg0, arg1, arg2);
}

String tr_plural(const char *one_key, const char *other_key, int64_t count) {
    return i18n().tr_plural(one_key, other_key, count);
}

} // namespace ui
