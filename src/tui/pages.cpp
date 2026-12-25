#include "tui/pages.hpp"

#include <algorithm>
#include <ftxui/screen/string.hpp>

#include "client/editing.hpp"
#include "client/library.hpp"

namespace bt {

using namespace ftxui;

static std::string padded(std::string s, int width) {
    s = fitted(s, width);
    for (int have = string_width(s); have < width; ++have) s += ' ';
    return s + "  ";
}

// ---------- Settings ----------

static std::string one_row(const json& value) {
    std::string out = plain(value);
    std::ranges::replace(out, '\n', ' ');
    return out;
}

void Settings::load() {
    app_.work(
        "settings", [self = std::static_pointer_cast<Settings>(shared_from_this())](Client& client) -> Done {
            std::vector<Row> rows;
            for (auto& s : client.call("setting.list")) {
                const bool own = !s["value"].is_null();
                const std::string value = one_row(own ? s["value"] : s.value("default", json()));
                rows.push_back({s["name"],
                                padded(plain(s["title"]), 38) + (value.empty() ? "–" : fitted(value, 60)),
                                own ? "" : "default", s});
            }
            // This one belongs to the machine of the user, and not to the library.
            const std::string own = chosen_editor();
            rows.insert(
                rows.begin(),
                {"editor",
                 padded("Editor on this computer", 38) + (own.empty() ? "–" : own),
                 own.empty() ? "is asked for" : "",
                 {{"name", "editor"},
                  {"title", "Editor on this computer"},
                  {"kind", "editor"},
                  {"value", own.empty() ? json() : json(own)},
                  {"help",
                   "For notes and fields. The variables VISUAL and EDITOR come first, if they are set."}}});
            return [self, rows] { self->show_matching(rows); };
        });
}

Elements Settings::details() const {
    if (!current()) return {};
    const json& s = current()->data;
    Elements out{words(plain(s["title"])) | bold, paragraph(plain(s["help"])), words("")};
    auto line = [&](const std::string& name, const std::string& value) {
        out.push_back(hbox({words(padded(name, 10)) | dim, paragraph(value) | flex}));
    };
    line("now", s["value"].is_null() ? "the default" : one_row(s["value"]));
    if (s.contains("default")) line("default", one_row(s["default"]));
    if (s.contains("choices")) line("possible", plain(s["choices"]));
    if (s["kind"] != "editor") line("command", "bibterm config set " + plain(s["name"]) + "=…");
    return out;
}

std::string Settings::why_not(Action action) const {
    if (action != Action::into && action != Action::edit && action != Action::remove)
        return "not for settings";
    return current() ? "" : "there is no setting here";
}

void Settings::set(const json& setting, const json& value) {
    if (value == setting["value"]) return;
    app_.work(
        "",
        [self = std::static_pointer_cast<Settings>(shared_from_this()), setting,
         value](Client& client) -> Done {
            client.call(
                "record.edit",
                {{"kind", "setting"},
                 {"id", "main"},
                 {"changes",
                  {{{"path", "/" + plain(setting["name"])}, {"old", setting["value"]}, {"new", value}}}}});
            return [self, setting, value] {
                self->app_.say(plain(setting["title"]) +
                               (value.is_null() ? ": back to the default" : ": changed"));
                self->load();
            };
        });
}

bool Settings::act(Action action) {
    if (!why_not(action).empty()) return false;
    const auto self = std::static_pointer_cast<Settings>(shared_from_this());
    const json s = current()->data;
    const std::string kind = s["kind"];
    const json now = s["value"].is_null() ? s.value("default", json("")) : s["value"];
    if (kind == "editor") {
        if (action != Action::remove) {
            app_.ask_for_editor([self] { self->load(); });
        } else {
            choose_editor("");
            load();
        }
    } else if (action == Action::remove) {
        set(s, nullptr);
    } else if (kind == "choice") {  // the next one
        const json& choices = s["choices"];
        const size_t place = static_cast<size_t>(std::ranges::find(choices, now) - choices.begin());
        set(s, choices[(place + 1) % choices.size()]);
    } else if (kind == "long") {
        const fs::path folder = fs::temp_directory_path() / ("bibterm-" + new_id()),
                       file = folder / "text.txt";
        fs::create_directories(folder);
        write_file(file, plain(now) + "\n");
        app_.edit_file(file, [self, s, now, folder, file](bool worked) {
            std::string text = read_file(file);
            while (text.ends_with('\n')) text.pop_back();
            fs::remove_all(folder);
            if (text != plain(now))
                self->set(s, text.empty() ? json() : json(text));
            else if (worked)
                self->app_.say("Nothing was changed");
        });
    } else {
        // Paths can be completed only here, and the engine may be somewhere else.
        const bool complete = kind == "file" && app_.is_local();
        app_.prompt(
            plain(s["title"]) + " (empty: the default)", plain(s["value"]),
            [self, s](const std::string& value) { self->set(s, value.empty() ? json() : json(value)); },
            complete ? paths : std::function<std::vector<Choice>(const std::string&)>());
    }
    return true;
}

// ---------- Pages ----------

void Page::load() {
    app_.work("page " + title_,
              [self = std::static_pointer_cast<Page>(shared_from_this())](Client& client) -> Done {
                  const Lines lines = self->lines_(client);
                  return [self, lines] {
                      std::vector<Row> rows;
                      self->runs_.clear();
                      for (auto& line : lines) {
                          const std::string id = std::to_string(rows.size()) + " " + line.name;
                          rows.push_back({id,
                                          (line.run ? "→ " : "  ") + padded(line.name, 30) + line.help,
                                          "",
                                          {{"name", line.name}, {"help", line.help}}});
                          if (line.run) self->runs_[id] = line.run;
                      }
                      self->show_matching(rows);
                      // The first time, the cursor is where something can be done.
                      const auto way =
                          std::ranges::find_if(rows, [&](auto& row) { return self->runs_.contains(row.id); });
                      if (std::exchange(self->first_, false) && way != rows.end())
                          self->move_to(static_cast<size_t>(way - rows.begin()));
                  };
              });
}

Elements Page::details() const {
    if (!current()) return {};
    return {words(plain(current()->data["name"])) | bold, paragraph(plain(current()->data["help"]))};
}

std::string Page::why_not(Action action) const {
    if (action != Action::into) return "not here";
    return current() && runs_.contains(current()->id)
               ? ""
               : "this line only shows something; those with → do something";
}

bool Page::act(Action action) {
    if (!why_not(action).empty()) return false;
    const Done run = runs_.at(current()->id);
    run();
    return true;
}

}  // namespace bt
