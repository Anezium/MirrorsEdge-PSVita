// Platform options use the same live widgets, navigation and data-store bindings as TdGameSettings.
#include "core/ui/vita_options.h"

#include <algorithm>
#include <cstring>

#include "core/me_hud.h"
#include "core/me_menus.h"
#include "core/me_world.h"
#include "core/ui/base.h"
#include "core/ui/data.h"

namespace amr::ui {
namespace {

struct Words {
    const char* labels[4];
    const char* help[4];
    const char *off, *on, *unlocked, *locked, *read_error, *write_error;
};

// The selector still uses the current font until the player accepts the new language.
// Use transliteration when the active font family lacks the original spelling.
const char* language_name(MeHudLanguage language, MeHudLanguage current) {
    using L = MeHudLanguage;
    if (language == L::JPN) return current == L::JPN ? "日本語" : "Nihongo";
    if (language == L::RUS && current != L::RUS) return "Russkiy";
    if (language == L::CZE && current != L::CZE && current != L::HUN &&
        current != L::POL) return "Cestina";
    return me_language_name(language);
}

constexpr Words translations[] = {
    {{"FRÉQUENCE", "GRIP L2/R2", "LANGUE", "MISES À JOUR"},
     {"Limiter à 30 ou 60 images par seconde.", "Utiliser le pavé tactile arrière pour L2 et R2.",
      "Changer la langue du jeu au retour au titre.", "Rechercher les mises à jour au démarrage."},
     "NON", "OUI", "60 FPS (libre)", "Menu principal", "Erreur de lecture", "Échec de la sauvegarde"},
    {{"FRAME RATE", "GRIP L2/R2", "LANGUAGE", "CHECK FOR UPDATES"},
     {"Choose a 30 FPS cap or unlock up to 60 FPS.", "Use the rear touch pad for L2 and R2.",
      "Change the game language on return to the title.", "Check for updates at startup."},
     "OFF", "ON", "60 FPS (Unlocked)", "Title menu only", "Save read error", "Save failed"},
    {{"BILDRATE", "L2/R2-GRIFF", "SPRACHE", "UPDATES SUCHEN"},
     {"30 oder bis zu 60 Bilder pro Sekunde.", "L2 und R2 am Rückseiten-Touchpad verwenden.",
      "Sprache bei Rückkehr zum Titel wechseln.", "Beim Start nach Updates suchen."},
     "AUS", "AN", "60 FPS (offen)", "Nur im Hauptmenü", "Lesefehler", "Speichern fehlgeschlagen"},
    {{"FOTOGRAMAS", "GRIP L2/R2", "IDIOMA", "ACTUALIZACIONES"},
     {"Limitar a 30 FPS o permitir hasta 60 FPS.", "Usar el panel táctil trasero para L2 y R2.",
      "Cambiar el idioma al volver al título.", "Buscar actualizaciones al iniciar."},
     "NO", "SÍ", "60 FPS (libre)", "Menú principal", "Error de lectura", "Error al guardar"},
    {{"FOTOGRAMMI", "GRIP L2/R2", "LINGUA", "AGGIORNAMENTI"},
     {"Limita a 30 FPS o consenti fino a 60 FPS.", "Usa il touch pad posteriore per L2 e R2.",
      "Cambia lingua al ritorno al titolo.", "Cerca aggiornamenti all'avvio."},
     "NO", "SÌ", "60 FPS (libero)", "Menu principale", "Errore di lettura", "Salvataggio fallito"},
    {{"LICZBA KLATEK", "UCHWYT L2/R2", "JĘZYK", "AKTUALIZACJE"},
     {"Ustaw 30 lub maksymalnie 60 klatek na sekundę.", "Użyj tylnego panelu dotykowego do L2 i R2.",
      "Zmień język po powrocie do menu głównego.", "Szukaj aktualizacji przy uruchomieniu."},
     "NIE", "TAK", "60 FPS (bez limitu)", "Tylko menu główne", "Błąd odczytu", "Błąd zapisu"},
    {{"ЧАСТОТА КАДРОВ", "НАКЛАДКА L2/R2", "ЯЗЫК", "ОБНОВЛЕНИЯ"},
     {"Выберите 30 или до 60 кадров в секунду.", "Используйте заднюю панель для L2 и R2.",
      "Изменить язык при возврате в главное меню.", "Проверять обновления при запуске."},
     "ВЫКЛ.", "ВКЛ.", "60 FPS (без лимита)", "Только в меню", "Ошибка чтения", "Ошибка сохранения"},
    {{"SNÍMKOVÁ FREKVENCE", "DRŽÁK L2/R2", "JAZYK", "AKTUALIZACE"},
     {"Zvolte 30 nebo až 60 snímků za sekundu.", "Pro L2 a R2 použijte zadní dotykový panel.",
      "Změnit jazyk po návratu do hlavní nabídky.", "Hledat aktualizace při spuštění."},
     "NE", "ANO", "60 FPS (bez limitu)", "Jen hlavní nabídka", "Chyba čtení", "Chyba ukládání"},
    {{"KÉPKOCKASZÁM", "L2/R2 MARKOLAT", "NYELV", "FRISSÍTÉSEK"},
     {"30 vagy legfeljebb 60 képkocka másodpercenként.", "A hátsó érintőpanel használata az L2 és R2 gombhoz.",
      "Nyelvváltás a főmenübe visszatérve.", "Frissítések keresése indításkor."},
     "KI", "BE", "60 FPS (korlátlan)", "Csak a főmenüben", "Olvasási hiba", "Sikertelen mentés"},
    {{"TAXA DE FOTOGRAMAS", "SUPORTE L2/R2", "IDIOMA", "ATUALIZAÇÕES"},
     {"Limitar a 30 FPS ou permitir até 60 FPS.", "Usar o painel tátil traseiro para L2 e R2.",
      "Mudar o idioma ao voltar ao menu principal.", "Procurar atualizações ao iniciar."},
     "NÃO", "SIM", "60 FPS (livre)", "Menu principal", "Erro de leitura", "Erro ao guardar"},
    {{"フレームレート", "L2/R2 グリップ", "言語", "アップデート"},
     {"30 FPS または 60 FPS を選択します。", "背面タッチパッドで L2 と R2 を使います。",
      "メインメニューで言語を変更します。", "起動時にアップデートを確認します。"},
     "オフ", "オン", "60 FPS (制限なし)", "メインメニューのみ", "ロードに失敗しました。", "セーブに失敗しました。"}
};
static_assert(std::size(translations) == kMeLanguages);

const Words& words(const MeVitaSettings& settings) {
    return translations[int(settings.profile->language)];
}

struct Row { const char *button, *label, *field; };
constexpr Row rows[] = {
    {"DifficultyOptionButton", "DifficultyLabel", "FrameRate"},
    {"SubtitlesOptionButton", "SubtitlesLabel", "Grip"},
    {"UnitOption", "UnitLabel", "Language"},
    {"ReticuleOptionButton", "ReticuleLabel", "Updates"}
};

Object* child(Runtime& r, Object* scene, const char* tag) {
    return find_child(r, scene, names().make(tag), true);
}

// Script fields in cooked objects need not be pointer aligned.
void text(const apt::Value& field, const std::string& value) {
    ScriptArray a;
    std::memcpy(&a, field.data, sizeof a);
    str_set(a, value);
    std::memcpy(const_cast<uint8_t*>(field.data), &a, sizeof a);
}

void bind_text(Runtime& r, Object* widget, const std::string& value, const char* property = "DataSource") {
    text(apt::property(widget, property).field("MarkupString"), value);
    if (r.world.get_bool(widget, "bInitialized")) r.ops(widget).refresh_value(r, widget, -1);
}

void link(Object* from, Face face, Object* to) {
    auto links = apt::property(from, "NavigationTargets").field("ForcedNavigationTarget");
    std::memcpy(const_cast<uint8_t*>(links.data) + face * sizeof to, &to, sizeof to);
}

// A private UIDataStore_TdStringList belongs to the scene and is unregistered after subscriber detach.
// Never add fields to TdStringList itself. Video and Audio use its original indices.
void resize_array(const apt::Value& field, int count) {
    ScriptArray a;
    const int stride = prop_element_stride(prop_inner(field.property));
    array_resize(a, count, stride);
    std::memset(a.data, 0, size_t(count) * size_t(stride));
    std::memcpy(const_cast<uint8_t*>(field.data), &a, sizeof a);
}

bool choices(Runtime& r, Object* scene, MeVitaSettings& settings) {
    auto* type = r.vm.linker().find_class("TdGame.UIDataStore_TdStringList");
    auto* field = type ? apt::find_property(type, "StringData") : nullptr;
    if (!field) return false;
    auto* store = r.vm.new_object(type, scene, names().make("VitaOptions"), nullptr, field);
    r.world.set_name(store, "Tag", names().make("VitaOptions"));
    // Registered resets CurrentValue for every collection. Populate the private lists after registration.
    if (!add_store(r, r.stores, store, nullptr)) return false;
    auto data = apt::property(store, "StringData");
    resize_array(data, 4);
    const auto& w = words(settings);
    const auto& profile = *settings.profile;
    const auto put = [&](int row, const std::vector<const char*>& values, size_t index) {
        const auto item = data.element(row);
        const auto tag = names().make(rows[row].field);
        std::memcpy(const_cast<uint8_t*>(item.field("Tag").data), &tag, sizeof tag);
        const auto list = item.field("Strings");
        resize_array(list, int(values.size()));
        for (size_t i = 0; i < values.size(); ++i) text(list.element(int(i)), values[i]);
        text(item.field("CurrentValue"), values[index]);
    };
    put(0, {"30 FPS", w.unlocked}, profile.perf_mode == MePerfMode::Performance60);
    put(1, {w.off, w.on}, profile.grip_rear_touch);
    std::vector<const char*> languages;
    size_t index = 0;
    if (settings.language_locked) languages.push_back(w.locked);
    else for (auto language : settings.languages) {
        if (language == profile.language) index = languages.size();
        languages.push_back(language_name(language, profile.language));
    }
    if (languages.empty()) languages.push_back(language_name(profile.language, profile.language));
    put(2, languages, index);
    put(3, {w.off, w.on}, profile.check_updates);
    return true;
}

void show_error(Runtime& r, const MeVitaSettings& settings) {
    const auto& w = words(settings);
    bind_text(r, child(r, settings.page, "DescriptionLabel"),
         me_save_read_blocked(settings.directory) ? w.read_error : w.write_error);
}

bool save(Runtime& r, MeVitaSettings& settings) {
    const auto index = [&](int i) { return get_int(child(r, settings.page, rows[i].button), "CurrentIndex", -1); };
    for (int i : {0, 1, 3})
        if (unsigned(index(i)) > 1) return false;
    auto next = *settings.profile;
    next.perf_mode = index(0) == 1 ? MePerfMode::Performance60 : MePerfMode::Quality30;
    next.grip_rear_touch = index(1) == 1;
    if (!settings.language_locked && !settings.languages.empty()) {
        if (size_t(index(2)) >= settings.languages.size()) return false;
        const auto language = settings.languages[size_t(index(2))];
        if (language != next.language) {
            next.language = language;
            next.chosen_language = me_language_code(language);
        }
    }
    next.check_updates = index(3) == 1;
    std::string error;
    if (!save_me_vita_options(settings.directory, next, error)) return false;
    const bool changed = next.grip_rear_touch != settings.profile->grip_rear_touch;
    *settings.profile = std::move(next);
    if (changed) {
        auto* state = r.vm.me_state;
        if (state && state->hud) state->hud->refresh_controls();
        refresh_binding_text(r);
    }
    return true;
}

}  // namespace

void add_vita_button(Runtime& r, Object* scene) {
    if (!me_vita_settings || !me_vita_settings->profile) return;
    const bool title = apt::is_a(scene, "TdUIScene_MainMenu");
    if (!title && !apt::is_a(scene, "TdUIScene_PauseOptions")) return;
    auto* last = child(r, scene, "GameSettingsButton");
    auto* first = child(r, scene, title ? "GamepadButton" : "GamepadSettingsButton");
    auto* previous = child(r, scene, title ? "ControlsButton" : "ControlsSettingsButton");
    if (!first || !last || !previous) return;
    // The model already owns cooked inactive states. Let make_states allocate a separate stack and masks.
    Vm::LeavingSpawn leaving(r.vm);
    const auto name = names().make("VitaSettingsButton");
    auto* button = r.vm.new_object(last->cls, last->outer, name, last, apt::find_property(last->cls, "InactiveStates"));
    button->archetype = last;
    own_components(r, button);
    r.vm.note_lifetime(button);
    r.world.set_name(button, "WidgetTag", name);
    r.world.set_bool(button, "bHidden", false);
    r.world.set_object(button, "InitialState", r.impl().types.enabled);
    set_number(button, "TabIndex", get_int(last, "TabIndex", 0) + 1);
    bind_text(r, button, "PS VITA", "CaptionDataSource");
    // All the rows dock to the top of the following one. Move the bottom anchor down the chain.
    auto& dock = dock_of(r, last);
    for (auto face : {Top, Bottom}) {
        dock.padding[face] = dock_of(r, previous).padding[face];
        dock.padding_scale[face] = dock_of(r, previous).padding_scale[face];
        dock.target[face] = button;
        dock.target_face[face] = Top;
    }
    link(first, Top, button);
    link(button, Bottom, first);
    link(last, Bottom, button);
    link(button, Top, last);
    auto& list = children_of(r, last->outer);
    array_resize(list, list.num + 1, sizeof(Object*));
    static_cast<Object**>(list.data)[list.num - 1] = button;
    r.vm.note_lifetime(last->outer);
}

bool open_vita_options(Runtime& r, Object* button) {
    auto* settings = me_vita_settings;
    if (!settings || !settings->profile || button->name != names().make("VitaSettingsButton")) return false;
    auto* source = r.vm.linker().find("TdUI_Options.TdGameSettings");
    if (!source || settings->page) return true;
    auto* page = copy_scene(r, source);
    r.world.set_name(page, "SceneTag", names().make("VitaSettings"));
    r.world.set_bool(page, "bSaveSceneValuesOnClose", false);
    settings->language_locked = !apt::is_a(scene_of(r, button), "TdUIScene_MainMenu");
    bool complete = child(r, page, "TitleLabel") && child(r, page, "DescriptionLabel") &&
                    child(r, page, "ButtonBar") && child(r, page, "LOIOptionButton");
    for (const auto& row : rows)
        complete = complete && child(r, page, row.button) && child(r, page, row.label);
    if (!complete || !choices(r, page, *settings)) {
        r.impl().closed.push_back(page);
        return true;
    }
    settings->page = page;
    const auto& w = words(*settings);
    bind_text(r, child(r, page, "TitleLabel"), "PS VITA");
    for (int i = 0; i < 4; ++i) {
        auto* option = child(r, page, rows[i].button);
        bind_text(r, option, std::string("<VitaOptions:") + rows[i].field + ">");
        bind_text(r, child(r, page, rows[i].label), w.labels[i]);
        r.world.set_bool(option, "bWrapOptions", true);
        link(option, Top, child(r, page, rows[(i + 3) % 4].button));
        link(option, Bottom, child(r, page, rows[(i + 1) % 4].button));
    }
    auto* extra = child(r, page, "LOIOptionButton");
    r.world.set_bool(extra, "bHidden", true);
    // GameSettings.SceneActivated normally forces Normal and moves focus to subtitles during play.
    initialize_scene(r, page, r.impl().player);
    r.world.set_bool(page, "bAllowDifficultyChange", true);
    Object* opened = nullptr;
    r.open(page, 0, &opened);
    if (!opened) {
        leave_vita_options(r, page);
        r.impl().closed.push_back(page);
        return true;
    }
    for (const auto& row : rows) {
        auto* option = child(r, page, row.button);
        // Keep the option button's own Left/Right script. No difficulty warning or retail profile edits.
        if (auto* at = slot(option, "__OnValueChanged__Delegate")) std::memset(at, 0, sizeof(ScriptDelegate));
        r.ops(option).set_enabled(r, option, true, 0);
    }
    if (settings->language_locked) {
        auto* language = child(r, page, "UnitOption");
        r.ops(language).set_enabled(r, language, false, 0);
        auto* label = child(r, page, "UnitLabel");
        r.ops(label).set_enabled(r, label, false, 0);
    }
    auto* bar = child(r, page, "ButtonBar");
    event_call(r, bar, "DisableButton", {1, false});
    for (int i = 0; bar && i < children_of(r, bar).num; ++i) {
        auto* item = child_of(r, bar, i);
        if (item && item->name == names().make("ButtonTemplate2")) r.world.set_bool(item, "bHidden", true);
    }
    if (me_save_read_blocked(settings->directory)) show_error(r, *settings);
    else bind_text(r, child(r, page, "DescriptionLabel"), w.help[0]);
    return true;
}

void leave_vita_options(Runtime& r, Object* scene) {
    auto* settings = me_vita_settings;
    if (!settings || scene != settings->page) return;
    remove_store(r, r.stores, find_store(r.stores, "VitaOptions"));
    settings->page = nullptr;
    settings->language_locked = false;
}

const char* vita_description(Runtime& r, Object* label, const std::string& markup) {
    auto* settings = me_vita_settings;
    if (!settings || !settings->page || label->name != names().make("DescriptionLabel") ||
        scene_of(r, label) != settings->page) return nullptr;
    if (me_save_read_blocked(settings->directory)) return words(*settings).read_error;
    // UpdateFocusLabelState runs before the focus chain has switched to the new child.
    constexpr const char* descriptions[] = {
        "<Strings:TdGameUI.TdGameSettings.DifficultyDesc>", "<Strings:TdGameUI.TdGameSettings.SubtitlesDesc>",
        "<Strings:TdGameUI.TdGameSettings.UnitDesc>", "<Strings:TdGameUI.TdGameSettings.ReticuleDesc>"};
    for (int i = 0; i < 4; ++i)
        if (same_text(markup, descriptions[i])) return words(*settings).help[i];
    return nullptr;
}

bool vita_options_key(Runtime& r, Object* scene, const InputEvent& event) {
    auto* settings = me_vita_settings;
    if (!settings || scene != settings->page || event.event == KeyEvent::Axis) return false;
    const bool accept = event.key == names().make("XboxTypeS_A");
    if (event.key == names().make("XboxTypeS_X")) return true;  // no retail reset
    if (!accept && event.key != names().make("XboxTypeS_B")) return false;
    if (event.event == KeyEvent::Released) {
        event_call(r, scene, "PlayInputKeyNotification", {event});
        if (accept && !save(r, *settings)) show_error(r, *settings);
        else r.close(scene);
    }
    return true;
}

}  // namespace amr::ui
