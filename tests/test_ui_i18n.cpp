#include "i18n.hpp"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

void test_catalog_parity_and_utf8() {
    ui::StringTable en;
    ui::StringTable es;
    assert(en.load_file("share/locale/en.lang"));
    assert(es.load_file("share/locale/es.lang"));
    assert(en.size() >= 40);
    assert(en.size() == es.size());

    /* Every English key exists in Spanish and vice versa. */
    for (size_t i = 0; i < en.size(); i++) {
        const char *k = en.key_at(i).c_str();
        assert(es.find(k) != nullptr);
    }
    for (size_t i = 0; i < es.size(); i++) {
        const char *k = es.key_at(i).c_str();
        assert(en.find(k) != nullptr);
    }

    assert(strcmp(en.find("common.ok"), "OK") == 0);
    assert(strcmp(es.find("common.ok"), "Aceptar") == 0);
    assert(strcmp(es.find("common.yes"), "S\xc3\xad") == 0);
    assert(strcmp(es.find("common.settings"), "Configuraci\xc3\xb3n") == 0);
    assert(strcmp(es.find("a11y.text_scale"), "Tama\xc3\xb1o de texto") == 0);
}

void test_locale_normalization_and_switching() {
    assert(ui::I18nManager::normalize_locale("es_AR.UTF-8") == "es");
    assert(ui::I18nManager::normalize_locale("es-ES") == "es");
    assert(ui::I18nManager::normalize_locale("EN_US.UTF-8") == "en");
    assert(ui::I18nManager::normalize_locale("C") == "en");
    assert(ui::I18nManager::normalize_locale("POSIX") == "en");
    assert(ui::I18nManager::normalize_locale("") == "en");
    assert(ui::I18nManager::normalize_locale(nullptr) == "en");

    ui::String last_notified;
    ui::i18n().on_locale_changed = [&](const char *loc) { last_notified = loc; };

    assert(ui::i18n().set_locale("en"));
    assert(strcmp(ui::i18n().current_locale(), "en") == 0);
    assert(last_notified == "en");
    assert(strcmp(ui::tr("menu.file"), "File") == 0);
    assert(ui::tr_fmt("status.selected", "Notes.txt", "Documents") == "Selected Notes.txt in Documents");
    assert(ui::tr_plural("items.one", "items.other", 1) == "1 item");
    assert(ui::tr_plural("items.one", "items.other", 5) == "5 items");

    /* Switch to Spanish at runtime and verify reordered placeholders {1} before {0}. */
    assert(ui::i18n().set_locale("es_AR.UTF-8"));
    assert(strcmp(ui::i18n().current_locale(), "es") == 0);
    assert(last_notified == "es");
    assert(strcmp(ui::tr("menu.file"), "Archivo") == 0);
    assert(strcmp(ui::tr("theme.high_contrast"), "Alto contraste") == 0);
    assert(ui::tr_fmt("status.selected", "Notas.txt", "Documentos") ==
           "En Documentos se seleccion\xc3\xb3 Notas.txt");
    assert(ui::tr_plural("items.one", "items.other", 1) == "1 elemento");
    assert(ui::tr_plural("items.one", "items.other", 0) == "0 elementos");

    /* Unknown locale returns false and preserves current locale; unknown key returns key itself. */
    assert(!ui::i18n().set_locale("zz"));
    assert(strcmp(ui::i18n().current_locale(), "es") == 0);
    assert(strcmp(ui::tr("nonexistent.key"), "nonexistent.key") == 0);

    /* Escape handling in inline .lang text. */
    ui::StringTable custom;
    const char *raw = "# comment\nline.msg = Hello\\nWorld\\t\\\\end\n";
    assert(custom.load_text(raw, strlen(raw)));
    assert(strcmp(custom.find("line.msg"), "Hello\nWorld\t\\end") == 0);

    ui::i18n().on_locale_changed.reset();
    assert(ui::i18n().set_locale("en"));
}

void test_app_catalog_overlay() {
    char tmp_dir[] = "/tmp/brisa-i18n-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);

    ui::String en_path = ui::String::format("%s/en.lang", tmp_dir);
    ui::String fr_path = ui::String::format("%s/fr.lang", tmp_dir);
    FILE *fe = fopen(en_path.c_str(), "w");
    assert(fe != nullptr);
    fputs("app.hello = Hello from app\napp.only_en = English fallback\n", fe);
    fclose(fe);

    FILE *ff = fopen(fr_path.c_str(), "w");
    assert(ff != nullptr);
    fputs("app.hello = Bonjour de l'application\n", ff);
    fclose(ff);

    ui::i18n().add_catalog_dir(tmp_dir);
    assert(ui::i18n().set_locale("en"));
    assert(strcmp(ui::tr("app.hello"), "Hello from app") == 0);

    assert(ui::i18n().set_locale("fr"));
    assert(strcmp(ui::i18n().current_locale(), "fr") == 0);
    assert(strcmp(ui::tr("app.hello"), "Bonjour de l'application") == 0);
    assert(strcmp(ui::tr("app.only_en"), "English fallback") == 0);
    assert(strcmp(ui::tr("menu.file"), "File") == 0);

    assert(ui::i18n().set_locale("en"));
    unlink(en_path.c_str());
    unlink(fr_path.c_str());
    rmdir(tmp_dir);
}

} // namespace

int main() {
    test_catalog_parity_and_utf8();
    test_locale_normalization_and_switching();
    test_app_catalog_overlay();
    printf("[PASS] test_ui_i18n\n");
    return 0;
}
