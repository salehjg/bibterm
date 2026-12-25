#include "tui/places.hpp"

#include <algorithm>
#include <ftxui/screen/string.hpp>

#include "client/display.hpp"
#include "client/editing.hpp"
#include "core/fold.hpp"
#include "core/versions.hpp"
#include "tui/pages.hpp"
namespace bt {

using namespace ftxui;

constexpr size_t kPage = 200;  // items that are loaded at a time

// ---------- Shared ----------

static bool one_of(Action action, std::initializer_list<Action> all) {
    return std::ranges::find(all, action) != all.end();
}

static std::string count_of(size_t n, const std::string& thing) {
    return std::to_string(n) + " " + thing + (n == 1 ? "" : "s");
}

static std::string beginning(const std::string& text) {
    size_t end = std::min<size_t>(text.size(), 40);
    while (end < text.size() && (text[end] & 0xC0) == 0x80) --end;  // not in the middle of a character
    return text.substr(0, end) + (end < text.size() ? "…" : "");
}
static Element line(const std::string& name, const std::string& value) {
    return hbox({words(name + " ") | dim | size(WIDTH, GREATER_THAN, 14), paragraph(value) | flex});
}

static Row work_row(const json& work) {
    const std::string id = work["id"],
                      note = (work.contains("item") ? "✓ " : "") + ("cited by " + text(work["cited"]));
    return {id.empty() ? work["openalex"].get<std::string>() : id, one_line(work["record"]), note, work,
            headline(work["record"])};
}

// The beginning of the details: title, year, authors and type in the styles of the list.
static Elements heading(const json& record) {
    const json& fields = record["fields"];
    auto field = [&](const char* name) { return plain(fields.value(name, json())); };
    Elements out{paragraph(headline(record).title) | bold};
    auto add = [&](const std::string& name, const std::string& value, Decorator style) {
        if (!value.empty())
            out.push_back(
                hbox({words(name) | dim | size(WIDTH, EQUAL, 14), paragraph(value) | style | flex}));
    };
    add("date", field("date"), color(Color::Cyan));
    add("authors", field("author"), [](Element e) { return e | italic | color(Color::Green); });
    add("type", headline(record).type, color(Color::Magenta));
    return out;
}

void edit_each(App& app, const std::vector<Row>& items, const json& changes, const std::string& done) {
    app.work("", [&app, items, changes, done](Client& client) -> Done {
        for (auto& row : items)
            client.call("record.edit", {{"kind", "item"}, {"id", row.data["id"]}, {"changes", changes}});
        return [&app, done] {
            app.say(done);
            app.changed();
        };
    });
}

void open_file(App& app, const std::string& item, const std::string& file) {
    app.say("Fetching the file …");
    app.work("", [&app, item, file](Client& client) -> Done {
        Workspace workspace;
        const Opened opened = open_copy([&]() -> Client& { return client; }, workspace, item, file);
        return [&app, opened, path = workspace.path(opened.copy).string()] {
            app.show(path);
            app.say(opened.remark.empty()
                        ? "Opened " + label(opened.copy) + "; after changing it, press w to upload"
                        : opened.remark);
        };
    });
}

void write_note(App& app, const std::string& item, const std::string& file) {
    app.work("", [&app, item, file](Client& client) -> Done {
        Workspace workspace;
        const Opened opened = open_note([&]() -> Client& { return client; }, workspace, item, file);
        const std::string path = workspace.path(opened.copy);
        return [&app, opened, path] {
            app.edit_file(path, [&app, opened](bool worked) {
                app.work("", [&app, opened, worked](Client& again) -> Done {
                    Workspace copies;
                    const bool changed = copies.changed(opened.copy);
                    const Closed closed = close_copy([&]() -> Client& { return again; }, copies, opened.copy);
                    return [&app, closed, tell = worked || changed] {
                        if (tell) app.say(closed.message);  // else the reason why it did not work is there
                        app.changed();
                    };
                });
            });
        };
    });
}

// The collections as rows. `depth` is for the ones at the top.
static std::vector<Row> tree_rows(const json& tree, const std::string& library, size_t depth) {
    std::vector<Row> rows;
    for (auto& c : tree)
        if (c["library"] == library)
            rows.push_back({c["id"],
                            std::string(2 * (depth + c["depth"].get<size_t>()), ' ') + plain(c["name"]),
                            text(c["count"]), c});
    return rows;
}

static json placed_in(const std::string& collection) {
    return json::array({{{"path", "/collections"}, {"add", collection}}});
}

// ---------- Collections ----------

std::vector<Action> Collections::actions() const {
    return {Action::into, Action::add, Action::edit, Action::remove};
}

void Collections::load() {
    app_.work("collections", [this](Client& client) -> Done {
        const json libraries = client.call("record.list", {{"kind", "library"}}),
                   tree = client.call("collection.tree"),
                   saved = client.call("record.list", {{"kind", "search"}});
        std::vector<Row> rows;
        auto add = [&](const std::string& id, const std::string& name, const std::string& query,
                       const std::string& library) {
            rows.push_back({"place " + id, name, "", {{"query", query}, {"library", library}}});
        };
        for (auto& library : libraries) {
            const std::string id = library["id"];
            add(id, libraries.size() == 1 ? "All items" : plain(library["name"]), "lib:" + id, id);
            for (auto& row : tree_rows(tree, id, 1)) rows.push_back(row);
        }
        add("unsure", "To identify", "is:unsure", "main");
        add("conflict", "Conflicts", "is:conflict", "main");
        add("trash", "Trash", "is:trashed", "main");
        rows.push_back({"page settings", "Settings", "", {{"page", "settings"}}});
        rows.push_back({"page data", "Data and backups", "", {{"page", "data"}}});
        for (auto& search : saved)
            add("@" + plain(search["id"]), "@" + plain(search["id"]), "@" + plain(search["id"]), "main");
        return [this, rows] {
            all_ = rows;
            show_matching(all_);
        };
    });
}

void Collections::moved() {
    const Row* row = current();
    if (!row) return;
    const json& data = row->data;
    if (data.contains("page")) return;
    if (data.contains("query"))
        app_.go_to({row->text, data["query"], data["library"]});
    else
        app_.go_to({data["path"], "in:" + row->id, data["library"], row->id});
}

void Collections::select(const std::string& id) {
    query_.clear();
    show_matching(all_);
    const auto row = std::ranges::find(rows_, id, &Row::id);
    if (row != rows_.end()) move_to(static_cast<size_t>(row - rows_.begin()));
}

std::string Collections::why_not(Action action) const {
    if (action == Action::add || (action == Action::into && current())) return "";
    if (!one_of(action, {Action::edit, Action::remove})) return "only for items, on the right";
    return current() && current()->data.contains("path") ? "" : "only for a collection";
}

bool Collections::act(Action action) {
    const Place place = app_.place();
    const auto job = [this](const std::string& method, const json& params) {
        app_.work("", [this, method, params](Client& client) -> Done {
            client.call(method, params);
            return [this] { app_.changed(); };
        });
    };
    switch (action) {
        case Action::into:
            if (const json& data = current()->data; !data.contains("page"))
                app_.focus_items();
            else if (data["page"] == "settings")
                app_.open(std::make_shared<Settings>(app_));
            else
                app_.open(data_page(app_));
            return true;
        case Action::add:
            app_.prompt("New collection", place.collection.empty() ? "" : place.name + "/",
                        [job, place](const std::string& path) {
                            if (!path.empty())
                                job("collection.find",
                                    {{"library", place.library}, {"path", path}, {"create", true}});
                        });
            return true;
        case Action::edit: {
            if (place.collection.empty()) return false;
            const std::string name = current()->data["name"];
            app_.prompt("New name", name, [job, place, name](const std::string& other) {
                if (!other.empty() && other != name)
                    job("record.edit", {{"kind", "collection"},
                                        {"id", place.collection},
                                        {"changes", {{{"path", "/name"}, {"old", name}, {"new", other}}}}});
            });
            return true;
        }
        case Action::remove:
            if (place.collection.empty()) return false;
            app_.ask(
                "Remove the collection " + place.name + "? Its items stay in the library.",
                [job, place] { job("record.remove", {{"kind", "collection"}, {"id", place.collection}}); });
            return true;
        default:
            return false;
    }
}

// ---------- Items ----------

std::vector<Order> Items::orders() const {
    return {{"added", "date added", "newest first", "oldest first", true},
            {"title", "title", "A to Z", "Z to A"},
            {"author", "author", "A to Z", "Z to A"},
            {"date", "year", "newest first", "oldest first", true},
            {"journal", "journal", "A to Z", "Z to A"},
            {"type", "type", "A to Z", "Z to A"},
            {"citekey", "citation key", "A to Z", "Z to A"},
            {"modified", "last change", "newest first", "oldest first", true}};
}

std::vector<Action> Items::actions() const {
    return {Action::into, Action::open, Action::note, Action::add, Action::citing, Action::put, Action::tag};
}

void Items::restart() {
    query_.clear();
    rows_.clear();
    load();
}

void Items::show_all() {
    if (query_.empty()) return;
    query_.clear();
    load();
}

json Items::wanted() const {
    const std::string place = app_.place().query;
    return {{"query", place + (query_.empty() ? "" : " (" + query_ + ")")}, {"sort", sort_key()}};
}

void Items::fetch(size_t from, size_t count, bool to_the_end) {
    json request = wanted();
    request["offset"] = from;
    request["limit"] = count;
    app_.work("items", [this, request, from, to_the_end](Client& client) -> Done {
        const json found = client.call("item.search", request);
        std::vector<Row> rows;
        for (auto& item : found["items"]) {
            const bool conflict = std::ranges::any_of(
                item["files"], [](auto& file) { return current_versions(file).size() > 1; });
            std::string note = item["files"].empty() ? "" : count_of(item["files"].size(), "file");
            if (item.contains("lookup")) note = "? " + note;
            if (conflict) note = "CONFLICT " + note;
            rows.push_back(
                {item["id"], one_line(item) + " " + plain(item["citekey"]), note, item, headline(item)});
        }
        return [this, request, from, to_the_end, rows, total = found["total"].get<size_t>()] {
            const json now = wanted();
            if (now["query"] != request["query"] || now["sort"] != request["sort"] || from > rows_.size())
                return;  // the user is somewhere else already
            std::vector<Row> all(rows_.begin(), rows_.begin() + static_cast<long>(from));
            all.insert(all.end(), rows.begin(), rows.end());
            show(all, total);
            if (to_the_end) move_to(rows_.size());
        };
    });
}

void Items::load() { fetch(0, std::max(rows_.size(), kPage)); }
void Items::more() { fetch(rows_.size(), kPage); }
void Items::rest() { fetch(rows_.size(), total_ - rows_.size(), true); }

Elements Items::details() const {
    if (!current()) return {words("")};
    const json& item = current()->data;
    const json& fields = item["fields"];
    Elements out = heading(item);
    out.push_back(line("key", plain(item["citekey"])));
    if (!item["tags"].empty()) out.push_back(line("tags", plain(item["tags"])));
    for (auto& file : item["files"]) out.push_back(line(plain(file["role"]), plain(file["name"])));
    for (auto& [name, value] : fields.items())
        if (name != "title" && name != "author" && name != "date" && name != "abstract")
            out.push_back(line(name, plain(value)));
    if (fields.contains("abstract")) out.push_back(line("abstract", plain(fields["abstract"])));
    return out;
}

void Items::add(const std::string& typed) {
    if (typed.empty()) return;
    app_.say("This can take a while; you can go on in the meantime");
    const Place place = app_.place();
    json defaults{{"library", place.library}, {"collections", json::array()}};
    if (!place.collection.empty()) defaults["collections"].push_back(place.collection);
    std::error_code no_file;
    if (const fs::path folder = expanded(typed); fs::is_directory(folder, no_file)) {
        const fs::path whole = fs::absolute(folder).lexically_normal();
        return app_.add_folder(whole.has_filename() ? whole : whole.parent_path(), defaults, place.name);
    }
    app_.work_slowly(
        "Adding " + fs::path(typed).filename().string(),
        [this, source = expanded(typed), defaults](Client& client) -> Done {
            std::string message;
            std::error_code error;
            const bool is_file = fs::exists(source, error);
            if (is_file && fs::path(source).extension() == ".bib") {
                const json result =
                    client.call("bibtex.import", {{"text", read_file(source)}, {"defaults", defaults}});
                message = "Added " + count_of(result["added"].size(), "item");
            } else {
                const json from =
                    is_file ? json{{"file", upload_file(client, source, "main")}} : json{{"id", source}};
                const json result = client.call("item.import", {{"source", from}, {"defaults", defaults}});
                const std::string status = result["status"];
                message =
                    (status == "exists"                       ? "Already there: "
                     : status == "attached"                   ? "The file now belongs to "
                     : status == "retry"                      ? "Added, and is identified in the background: "
                     : status == "found" || status == "added" ? "Added "
                                                              : "Added, but press i to say what it is: ") +
                    one_line(result["item"]);
            }
            return [this, message] {
                app_.say(message);
                app_.changed();
            };
        });
}

void Items::edit(const json& item) {
    const fs::path folder = fs::temp_directory_path() / ("bibterm-" + new_id()), file = folder / "item.txt";
    fs::create_directories(folder);
    write_file(file, item_text(item));
    app_.edit_file(file, [this, item, folder, file](bool worked) {
        json changes;
        try {
            changes = changes_in_text(item, read_file(file));
        } catch (const Error& e) {
            return app_.say(e.what() + std::string("; your text is in ") + file.string(), true);
        }
        fs::remove_all(folder);
        if (!changes.empty())
            edit_each(app_, {{item["id"], "", "", item}}, changes, "Changed " + plain(item["citekey"]));
        else if (worked)
            app_.say("Nothing was changed");
    });
}

void Items::tag(const std::string& tags) {
    json changes = json::array();
    std::string word;
    for (const char c : tags + ",") {
        if (c != ',') {
            word += c;
            continue;
        }
        word.erase(0, word.find_first_not_of(' '));
        while (word.ends_with(' ')) word.pop_back();
        const bool remove = word.starts_with('-');
        if (word.size() > remove)
            changes.push_back({{"path", "/tags"}, {remove ? "remove" : "add", word.substr(remove)}});
        word.clear();
    }
    if (!changes.empty())
        edit_each(app_, chosen(), changes, "Changed the tags of " + count_of(chosen().size(), "item"));
}

void Items::remove() {
    const auto items = chosen();
    const std::string count = count_of(items.size(), "item");
    const Place place = app_.place();
    if (place.query == "is:trashed")
        return app_.say("This is the trash; u brings back what was moved here last");
    if (place.collection.empty())
        app_.ask("Move " + count + " to the trash?", [this, items, count] {
            edit_each(app_, items, json::array({{{"path", "/trashed"}, {"new", true}}}),
                      "Moved " + count + " to the trash");
        });
    else
        app_.ask("Take " + count + " out of " + place.name + "?", [this, items, count, place] {
            edit_each(app_, items, json::array({{{"path", "/collections"}, {"remove", place.collection}}}),
                      "Took " + count + " out of " + place.name);
        });
    // What is in a collection below stays there.
}

static Subject of_item(const json& item) { return {headline(item).title, {{"id", item["id"]}}}; }

std::string Items::why_not(Action action) const {
    return action == Action::add || current() ? "" : "there is no item here";
}

bool Items::act(Action action) {
    if (action == Action::add) {
        app_.prompt(
            "Add a DOI, arXiv ID, ISBN, file or folder", "",
            [this](const std::string& source) { add(source); }, paths);
        return true;
    }
    if (!current()) return false;
    const json item = current()->data;
    switch (action) {
        case Action::files:
            app_.open(std::make_shared<Files>(app_, item));
            return true;
        case Action::into:
        case Action::open: {
            const std::string page = web_address(item);
            if (item["files"].empty() && !page.empty()) {
                app_.show(page);
                app_.say("It has no files, so this opened " + page + "; f lists its files, to attach some");
            } else if (action == Action::open && !item["files"].empty()) {
                open_file(app_, item["id"], "");
            } else {
                app_.open(std::make_shared<Files>(app_, item));
            }
            return true;
        }
        case Action::note:
            write_note(app_, item["id"], "");
            return true;
        case Action::edit:
            edit(item);
            return true;
        case Action::remove:
            remove();
            return true;
        case Action::put:
            app_.open(std::make_shared<Chooser>(app_, chosen()));
            return true;
        case Action::citing:
            app_.open(std::make_shared<Works>(app_, of_item(item), "citing", app_.place()));
            return true;
        case Action::references:
            app_.open(std::make_shared<Works>(app_, of_item(item), "cited", app_.place()));
            return true;
        case Action::identify:
            app_.open(std::make_shared<Suggestions>(app_, item));
            return true;
        case Action::tag:
            app_.prompt("Tags, separated by commas; - in front removes", "",
                        [this](const std::string& tags) { tag(tags); });
            return true;
        case Action::copy: {
            std::string keys;
            for (auto& row : chosen()) keys += (keys.empty() ? "" : ",") + plain(row.data["citekey"]);
            app_.copy(keys);
            app_.say("Copied " + keys);
            return true;
        }
        case Action::undo:
            app_.work("", [this, item](Client& client) -> Done {
                client.call("record.undo", {{"kind", "item"}, {"id", item["id"]}});
                return [this, item] {
                    app_.say("Undid the last change to " + plain(item["citekey"]));
                    app_.changed();
                };
            });
            return true;
        default:
            return false;
    }
}

// ---------- Files ----------

std::vector<Action> Files::actions() const {
    return {Action::open, Action::note, Action::add, Action::remove, Action::back};
}

void Files::load() {
    app_.work("files",
              [self = std::static_pointer_cast<Files>(shared_from_this()),
               id = item_["id"]](Client& client) -> Done {
                  const json item = client.call("record.get", {{"kind", "item"}, {"id", id}});
                  return [self, item] {
                      self->item_ = item;
                      std::vector<Row> rows;
                      for (auto& file : item["files"]) {
                          const auto current = current_versions(file);
                          rows.push_back({file["id"], plain(file["name"]),
                                          (current.size() > 1 ? "CONFLICT  " : "") + plain(file["role"]) +
                                              "  " + size_text(current.back()) + "  " +
                                              local_time(plain(current.back()["time"])).substr(0, 10),
                                          file});
                      }
                      const std::string key = self->sort_key(), column = key.substr(key.starts_with('-'));
                      auto value = [&](const Row& row) -> json {
                          const json newest = current_versions(row.data).back();
                          return column == "name"   ? json(bt::sort_key(row.text))
                                 : column == "size" ? newest["size"]
                                 : column == "kind" ? row.data["role"]
                                                    : newest["time"];
                      };
                      if (column != "added")
                          std::ranges::stable_sort(rows, [&](auto& a, auto& b) {
                              return key == column ? value(a) < value(b) : value(b) < value(a);
                          });
                      else if (key != column)
                          std::ranges::reverse(rows);
                      self->show_matching(rows);
                  };
              });
}

std::vector<Order> Files::orders() const {
    return {{"added", "date added", "oldest first", "newest first"},
            {"changed", "last change", "newest first", "oldest first", true},
            {"name", "name", "A to Z", "Z to A"},
            {"size", "size", "largest first", "smallest first", true},
            {"kind", "kind", "A to Z", "Z to A"}};
}

Elements Files::details() const {
    if (!current()) return {};
    Elements out{words(current()->text) | bold};
    const json& versions = current()->data["versions"];
    for (auto version = versions.rbegin(); version != versions.rend(); ++version)
        out.push_back(words(local_time(plain((*version)["time"])) + "  " + plain((*version)["device"]) +
                            "  " + size_text(*version)));
    return out;
}

std::string Files::why_not(Action action) const {
    if (one_of(action, {Action::add, Action::note})) return "";
    if (!one_of(action, {Action::into, Action::open, Action::remove}))
        return "not for files; h goes back to the item";
    return current() ? "" : "there is no file here";
}

bool Files::act(Action action) {
    const std::string item = item_["id"];
    const auto self = std::static_pointer_cast<Files>(shared_from_this());
    if (action == Action::add) {
        app_.prompt(
            "Attach the file", "",
            [self, item](const std::string& path) {
                if (path.empty()) return;
                self->app_.work("", [self, item, path = expanded(path)](Client& client) -> Done {
                    client.call("file.add",
                                {{"item", item}, {"file", upload_file(client, path, "attachment")}});
                    return [self] {
                        self->load();
                        self->app_.changed();
                    };
                });
            },
            paths);
        return true;
    }
    if (action == Action::note && (!current() || current()->data["role"] != "note")) {
        write_note(app_, item, "");
        return true;
    }
    if (!current()) return false;
    const json file = current()->data;
    switch (action) {
        case Action::into:
        case Action::open:
        case Action::note:
            if (file["role"] == "note")
                write_note(app_, item, file["name"]);
            else
                open_file(app_, item, file["name"]);
            return true;
        case Action::remove:
            app_.ask("Remove " + plain(file["name"]) + " from the item?", [self, item, file] {
                self->app_.work("", [self, item, file](Client& client) -> Done {
                    client.call("file.edit", {{"item", item}, {"file", file["id"]}, {"remove", true}});
                    return [self] {
                        self->load();
                        self->app_.changed();
                    };
                });
            });
            return true;
        default:
            return false;
    }
}

// ---------- Works ----------

Works::Works(App& app, Subject subject, const std::string& direction, const Place& place, int depth)
    : List(app), subject_(std::move(subject)), direction_(direction), place_(place), depth_(depth) {}

std::string Works::title() const {
    return (depth_ > 1 ? "Level " + std::to_string(depth_) + ": works " : "Works ") +
           (direction_ == "citing" ? "that cite " : "cited by ") + beginning(subject_.title) + ", " +
           order_text() + (partial_ ? ", of the newest 1,000" : "") +
           (left_out_ ? ", " + std::to_string(left_out_) + " here already" : "") + (loading_ ? " …" : "");
}

std::vector<Order> Works::orders() const {
    return {{"date", "date", "newest first", "oldest first", true},
            {"cited", "citations", "most cited first", "least cited first", true},
            {"title", "title", "A to Z", "Z to A"},
            {"author", "author", "A to Z", "Z to A"},
            {"journal", "journal", "A to Z", "Z to A"}};
}

std::vector<Action> Works::actions() const {
    return {Action::add, Action::citing, Action::references, Action::open, Action::sort, Action::back};
}

void Works::load() {
    json wanted = subject_.wanted;
    wanted.update(
        {{"direction", direction_}, {"query", query_}, {"sort", sort_key()}, {"library", place_.library}});
    if (!place_.collection.empty()) wanted["collection"] = place_.collection;
    pages_ = std::make_shared<Citations>(wanted);
    loading_ = false;
    left_out_ = 0;
    partial_ = false;
    show({}, 0);
    more();
}

void Works::more() {
    if (loading_ || !pages_->more()) return;
    loading_ = true;
    app_.work_slowly(
        "Citations of " + beginning(subject_.title),
        [self = std::static_pointer_cast<Works>(shared_from_this()), pages = pages_](Client& client) -> Done {
            std::vector<Row> rows;
            std::string problem;
            try {
                while (rows.empty() && pages->more())
                    for (auto& work : pages->next(client)) rows.push_back(work_row(work));
            } catch (const Error& e) {
                if (e.code == "unreachable") throw;
                problem = e.what();
            }
            return [self, pages, rows, problem] {
                if (pages != self->pages_) return;  // another search has begun
                self->loading_ = false;
                self->left_out_ = pages->left_out;
                self->partial_ = pages->partial;
                if (!problem.empty()) return self->app_.say(problem, true);
                std::vector<Row> all = self->rows_;
                all.insert(all.end(), rows.begin(), rows.end());
                self->show(
                    all, pages->more() ? pages->total - std::min(pages->total, pages->left_out) : all.size());
            };
        });
}

Elements Works::details() const {
    if (!current()) return {};
    const json& work = current()->data;
    const json& fields = work["record"]["fields"];
    Elements out = heading(work["record"]);
    out.push_back(line("", work_details(work)));
    if (fields.contains("abstract")) out.push_back(line("abstract", plain(fields["abstract"])));
    return out;
}

// Adds what is marked in this list, and goes back to the items.
void Works::add() {
    const auto works = chosen();
    json collections = json::array();
    if (!place_.collection.empty()) collections.push_back(place_.collection);
    app_.work_slowly("Adding " + count_of(works.size(), "work"),
                     [&app = app_, works, collections, place = place_](Client& client) -> Done {
                         size_t added = 0;
                         std::string problem;
                         for (auto& row : works) try {
                                 add_work(client, row.data, place.library, collections);
                                 ++added;
                             } catch (const Error& e) {
                                 if (e.code == "unreachable") throw;
                                 problem = "; not " + beginning(row.head->title) + ": " + e.what();
                             }
                         return [&app, place, added, problem] {
                             app.say("Added " + count_of(added, "work") + " to " + place.name + problem,
                                     !problem.empty());
                             app.changed();
                         };
                     });
    const size_t others = app_.close_all(*this);
    app_.say(
        "Adding " + count_of(works.size(), "work") + " …" +
        (others ? " What was marked in the lists before (" + std::to_string(others) + ") is not added" : ""));
}

std::string Works::why_not(Action action) const {
    if (!one_of(action,
                {Action::add, Action::citing, Action::references, Action::into, Action::open, Action::copy}))
        return "only for items in your library";
    return current() ? "" : loading_ ? "still loading" : "there is no work here";
}

bool Works::act(Action action) {
    if (!current()) return false;
    const json work = current()->data;
    const std::string id = work["id"], page = web_address(work["record"]);
    switch (action) {
        case Action::add: {
            const auto self = shared_from_this();  // the list is closed by this
            add();
            return true;
        }
        case Action::citing:
        case Action::references:
            app_.open(std::make_shared<Works>(
                app_, Subject{current()->head->title, {{"openalex", work["openalex"]}}},
                action == Action::citing ? "citing" : "cited", place_, depth_ + 1));
            return true;
        case Action::into:
        case Action::open:
            if (!page.empty()) app_.show(page);
            app_.say(page.empty() ? "It has no web page" : "Opened " + page);
            return true;
        case Action::copy: {
            std::string ids;
            for (auto& row : chosen()) ids += (ids.empty() ? "" : " ") + row.id;
            app_.copy(ids);
            app_.say("Copied " + ids);
            return true;
        }
        default:
            return false;
    }
}

// ---------- Choosing a collection ----------

std::vector<Action> Chooser::actions() const { return {Action::into, Action::add, Action::back}; }

void Chooser::load() {
    app_.work("chooser",
              [self = std::static_pointer_cast<Chooser>(shared_from_this()),
               library = app_.place().library](Client& client) -> Done {
                  const auto rows =
                      tree_rows(client.call("collection.tree", {{"library", library}}), library, 0);
                  return [self, rows] { self->show_matching(rows); };
              });
}

std::string Chooser::why_not(Action action) const {
    if (action == Action::add) return "";
    if (!one_of(action, {Action::into, Action::put})) return "first choose a collection, or go back";
    return current() ? "" : "there is no collection here";
}

bool Chooser::act(Action action) {
    const auto self = std::static_pointer_cast<Chooser>(shared_from_this());
    if (action == Action::add) {
        app_.prompt("New collection", current() ? plain(current()->data["path"]) + "/" : "",
                    [self, library = app_.place().library](const std::string& path) {
                        if (path.empty()) return;
                        self->app_.work("", [self, library, path](Client& client) -> Done {
                            client.call("collection.find",
                                        {{"library", library}, {"path", path}, {"create", true}});
                            return [self] { self->load(); };
                        });
                    });
        return true;
    }
    if ((action != Action::into && action != Action::put) || !current()) return false;
    edit_each(app_, items_, placed_in(current()->id),
              "Put " + count_of(items_.size(), "item") + " into " + plain(current()->data["path"]));
    app_.close();
    return true;
}

// ---------- Identifying ----------

static const std::string kMerged = "You had this already, and the file is there now: ";
std::vector<Action> Suggestions::actions() const {
    return {Action::into, Action::add, Action::remove, Action::back};
}

void Suggestions::show_found() {
    std::vector<Row> rows;
    for (auto& s : item_.value("lookup", json::object()).value("suggestions", json::array())) {
        const json record{{"fields", s}, {"type", s["type"]}};
        rows.push_back({s["id"], one_line(record), plain(s["id"]), s, headline(record)});
    }
    show_matching(rows);
}

void Suggestions::load() {
    if (item_.contains("lookup") && item_["lookup"]["status"] == "unsure") return show_found();
    app_.work_slowly(
        "Identifying " + plain(item_["citekey"]),
        [self = std::static_pointer_cast<Suggestions>(shared_from_this()),
         id = item_["id"]](Client& client) -> Done {
            const json result = client.call("item.lookup", {{"id", id}});
            return [self, result] {
                self->item_ = result["item"];
                if (result["status"] == "found" || result["status"] == "attached") {
                    self->app_.close(*self);
                    self->app_.say((result["status"] == "found" ? "This is " : kMerged) +
                                   one_line(self->item_));
                } else {
                    self->app_.say(
                        "Not certain. Take one with Enter, type its DOI with a, or say with d that it "
                        "is none");
                    self->show_found();
                }
                self->app_.changed();
            };
        });
}

void Suggestions::accept(const std::string& id) {
    app_.work_slowly("Identifying " + plain(item_["citekey"]),
                     [this, item = item_["id"], id](Client& client) -> Done {
                         const json saved = client.call("item.accept", {{"id", item}, {"suggestion", id}});
                         return [&app = app_, saved, merged = saved["id"] != item] {
                             app.say((merged ? kMerged : "Saved ") + one_line(saved));
                             app.changed();
                         };
                     });
    app_.close();
}

std::string Suggestions::why_not(Action action) const {
    if (one_of(action, {Action::add, Action::remove})) return "";
    if (action != Action::into) return "first say what the item is, or go back";
    return current() ? "" : "there is no suggestion";
}

bool Suggestions::act(Action action) {
    if (action == Action::add) {
        const auto self = std::static_pointer_cast<Suggestions>(shared_from_this());
        app_.prompt("Its DOI, arXiv ID or ISBN", "", [self](const std::string& id) {
            if (!id.empty()) self->accept(id);
        });
    } else if (action == Action::remove) {
        accept("");
    } else if (action == Action::into && current()) {
        accept(current()->id);
    } else {
        return false;
    }
    return true;
}

// ---------- Sorting ----------

void Orders::load() {
    std::vector<Row> rows;
    for (auto& order : target_->orders()) {
        const bool now = target_->is_order(order.id);
        rows.push_back({order.id, order.label, now ? "now: " + target_->order_text() : order.usual});
    }
    show_matching(rows);
}

std::string Orders::why_not(Action action) const {
    return action == Action::into && current() ? "" : "first choose an order, or go back";
}

bool Orders::act(Action action) {
    if (action != Action::into || !current()) return false;
    const auto target = target_;
    const std::string order = current()->id;
    app_.close();
    target->sort_by(order);
    return true;
}

// ---------- Help ----------

void Help::load() {
    std::vector<Row> rows;
    for (auto& b : bindings()) {
        std::string keys = b.keys;
        for (int width = string_width(keys); width < 12; ++width) keys += ' ';
        rows.push_back({b.label, keys + "  " + b.help});
    }
    show_matching(rows);
}

}  // namespace bt
