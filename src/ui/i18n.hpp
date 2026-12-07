#ifndef WINLINUX_UI_I18N_HPP
#define WINLINUX_UI_I18N_HPP

#include "base.hpp"

#include <stddef.h>
#include <stdint.h>

namespace ui {

/* Key-value UTF-8 string catalog for a single locale (e.g. "en" or "es"). */
class StringTable {
  public:
    StringTable() = default;

    void clear() { entries_.clear(); }
    size_t size() const { return entries_.size(); }
    const String &key_at(size_t index) const { return entries_[index].key; }
    const String &value_at(size_t index) const { return entries_[index].value; }

    bool set(const char *key, const char *value);
    const char *find(const char *key) const;

    /* Parses key = value lines (# comments, \n/\t/\\ escapes). Returns true if valid. */
    bool load_text(const char *data, size_t len);
    bool load_file(const char *path);

  private:
    struct Entry {
        String key;
        String value;
    };

    Vec<Entry> entries_;
};

/* Process-wide localization manager shipping English ("en") and Spanish ("es"). */
class I18nManager {
  public:
    I18nManager();

    /* Normalizes POSIX locale tags (e.g. "es_AR.UTF-8" -> "es", "en_US" -> "en"). */
    static String normalize_locale(const char *raw);

    /* Detects preferred locale from LC_ALL / LC_MESSAGES / LANG (fallback "en"). */
    static String detect_system_locale();

    /* Loads the requested locale ("en" or "es") and notifies listeners. Returns true if found. */
    bool set_locale(const char *locale_name);
    const char *current_locale() const { return current_locale_.c_str(); }

    /* Looks up translated string with fallback: active locale -> English -> raw key. */
    const char *tr(const char *key) const;

    /* Positional placeholder formatting supporting {0}, {1}, {2} in any order. */
    String tr_fmt(const char *key, const char *arg0, const char *arg1 = nullptr,
                  const char *arg2 = nullptr) const;

    /* Singular/plural lookup substituting {0} with count. */
    String tr_plural(const char *one_key, const char *other_key, int64_t count) const;

    const StringTable &active_table() const { return active_; }
    const StringTable &fallback_table() const { return fallback_; }

    Callback<void(const char *locale)> on_locale_changed;

  private:
    bool load_catalog_for(const char *lang, StringTable *dst) const;
    void ensure_initialized() const;

    mutable bool initialized_;
    mutable String current_locale_;
    mutable StringTable active_;
    mutable StringTable fallback_;
};

I18nManager &i18n();

/* Convenience translation functions. */
const char *tr(const char *key);
String tr_fmt(const char *key, const char *arg0, const char *arg1 = nullptr,
              const char *arg2 = nullptr);
String tr_plural(const char *one_key, const char *other_key, int64_t count);

} // namespace ui

#endif
