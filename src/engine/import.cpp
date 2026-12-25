// Adding documents and references: what is it, do we have it already, and who decides if that is not clear.

#include <algorithm>
#include <map>

#include "core/bibtex.hpp"
#include "core/fold.hpp"
#include "core/versions.hpp"
#include "engine/engine.hpp"
#include "engine/openalex.hpp"

namespace bt {

// The language data for text recognition is fetched when it is needed for the first time.
std::string Engine::languages() {
    const std::string wanted = db_.setting("ocr");
    if (wanted.empty() || wanted == "off") return "";
    const fs::path folder = data_ / "cache" / "languages";
    fs::create_directories(folder);
    for (size_t at = 0; at <= wanted.size();) {
        const size_t end = std::min(wanted.find('+', at), wanted.size());
        const std::string language = wanted.substr(at, end - at), file = language + ".traineddata";
        at = end + 1;
        if (language.empty() || language.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != language.npos)
            throw Error("invalid", "the setting ocr must be languages such as eng+deu, not " + wanted);
        if (fs::exists(folder / file)) continue;
        const Response answer =
            fetch("https://raw.githubusercontent.com/tesseract-ocr/tessdata_fast/4.1.0/" + file, {});
        if (answer.status == 404)
            throw Error("invalid", "there is no text recognition for the language " + language);
        if (answer.status != 200)
            throw Error("failed", "cannot fetch the language data for text recognition");
        write_file(folder / file, answer.body);
    }
    return wanted;
}

// The first pages of a document. This and the lookup can take a while, so they never run inside a
// transaction.
static json first_pages(Documents& documents, const std::string& hash, const std::string& name) {
    json document = documents.read(hash, name, 1, 3);
    if (document[0].value("pages", 0) >= 50)  // a book: the ISBN comes later
        for (auto& page : documents.read(hash, name, 4, 12))
            if (page.contains("page")) document.push_back(page);
    return document;
}

Fetch Engine::remembering(bool in_a_hurry) {
    using Clock = std::chrono::steady_clock;
    return [this, end = in_a_hurry ? Clock::now() + patience : Clock::time_point::max(),
            answers = std::make_shared<std::map<std::string, Response>>()](const std::string& url,
                                                                           const Headers& headers) {
        const auto known = answers->find(url);
        if (known != answers->end()) return known->second;
        if (Clock::now() > end) return Response{};
        const Response answer = fetch(url, headers);
        if (answer.status == 200 || answer.status == 404) answers->emplace(url, answer);
        return answer;
    };
}

Identified Engine::identify(const std::string& hash, const std::string& name, std::string& title,
                            const Fetch& services, bool with_ai) {
    Identified result;
    if (!Documents::readable(name)) return result;
    Clues clues;
    try {
        clues = collect_clues(first_pages(documents_, hash, name));
    } catch (const Error& e) {
        if (e.code != "invalid") throw;  // not readable: it is still worth keeping
        return result;
    }
    if (clues.front.empty()) try {
            if (const std::string l = languages(); !l.empty())
                clues = collect_clues(documents_.read(hash, name, 1, 2, l));
        } catch (const Error& e) {
            if (e.code != "failed") throw;  // no connection to get the language data: go on without
        }
    if (!clues.titles.empty()) title = clues.titles[0];
    if (db_.setting("lookup") == "off") return result;
    result = Lookup(services).identify(clues);
    // A language model may see what the title is. What it says is only searched for; the rules stay the same.
    if (result.match || !result.complete || !with_ai || !ai("ai")) return result;
    json said;
    try {
        said = json_in(chat_server().chat(prompt("title"), clues.front.substr(0, 4000)), '{');
    } catch (const Error&) {
        return result;  // it was only an attempt
    }
    const json guess = said.is_object() ? said.value("title", json()) : json();
    if (!guess.is_string() || clues.front.find(fold(guess.get<std::string>())) == std::string::npos)
        return result;
    clues.dois.clear();
    clues.isbns.clear();
    clues.titles = {guess};
    Identified by_guess = Lookup(services).identify(clues);
    if (!by_guess.match && !result.suggestions.empty()) by_guess.suggestions = result.suggestions;
    return by_guess;
}

// ---------- Duplicates ----------

// What makes two items the same work. Empty if the item does not tell.
static std::vector<std::string> marks(const json& item) {
    const json& fields = item.at("fields");
    auto field = [&](const char* name) {
        const json value = fields.value(name, json());
        return value.is_string() ? value.get<std::string>() : "";
    };
    std::vector<std::string> out;
    if (const std::string doi = lower(field("doi")); !doi.empty()) out.push_back("doi " + doi);
    if (const std::string arxiv = lower(field("eprint")); !arxiv.empty()) out.push_back("eprint " + arxiv);
    if (const std::string isbn = fold(field("isbn")); !isbn.empty() && item.value("type", "") == "book")
        out.push_back("isbn " + isbn);
    const std::string title = fold(field("title")), url = field("url");
    if (weight(title) >= 20) out.push_back("title " + title + " " + field("date").substr(0, 4));
    if (!url.empty() && !title.empty()) out.push_back("url " + url + " " + title);
    return out;
}

// Tells whether a library has a work already.
std::function<std::optional<json>(const json&)> Engine::known_works(const std::string& library,
                                                                    const std::string& except) {
    std::map<std::string, json> known;
    for (auto& item : db_.find("item"))
        if (!item.value("trashed", false) && item["library"] == library && item["id"] != except)
            for (auto& mark : marks(item)) known.emplace(mark, item);
    return [known](const json& record) -> std::optional<json> {
        for (auto& mark : marks(record))
            if (const auto found = known.find(mark); found != known.end()) return found->second;
        return std::nullopt;
    };
}

static std::string first_family(const json& record) {
    const json authors = record.at("fields").value("author", json::array());
    if (!authors.is_array() || authors.empty() || !authors[0].is_string()) return "";
    const std::string name = authors[0];
    return fold(name.substr(0, name.find(',')));
}

// The item that a file with this record belongs to. A preprint also belongs to the published work, which has
// another DOI and often another year, but the same title and first author.
std::optional<json> Engine::home_of(const json& record, const std::string& library,
                                    const std::string& except) {
    if (auto same = known_works(library, except)(record)) return same;
    const json named = record["fields"].value("title", json());
    const std::string title = named.is_string() ? fold(named) : "", author = first_family(record);
    if (record.value("type", "") != "preprint" || weight(title) < 20 || author.empty()) return std::nullopt;
    for (auto& item : db_.find("item")) {
        const json name = item["fields"].value("title", json());
        if (item["id"] != except && item["library"] == library && !item.value("trashed", false) &&
            item["type"] != "preprint" && name.is_string() && fold(name) == title &&
            first_family(item) == author)
            return item;
    }
    return std::nullopt;
}

json Engine::duplicates() {
    std::map<std::string, json> groups;
    for (auto& item : db_.find("item"))
        if (!item.value("trashed", false))
            for (auto& mark : marks(item)) groups[mark].push_back(item);
    json out = json::array();
    std::map<json, bool> seen;
    for (auto& [mark, items] : groups) {
        if (items.size() < 2) continue;
        json ids = json::array();
        for (auto& item : items) ids.push_back(item["id"]);
        if (!seen.emplace(ids, true).second) continue;  // the same items share a DOI and a title
        out.push_back({{"reason", mark.substr(0, mark.find(' '))}, {"items", items}});
    }
    return out;
}

// ---------- Citations ----------

json Engine::citations(const json& wanted) {
    // Either of an item, or of a work from an earlier list, which need not be in any library.
    std::string work = wanted.value("openalex", ""), collection = wanted.value("collection", "");
    if (!work.empty() &&
        (work[0] != 'W' || work.size() < 2 || work.find_first_not_of("0123456789", 1) != work.npos))
        throw Error("invalid", "not an ID of OpenAlex: " + work);
    const json item = work.empty() ? get("item", wanted.at("id")) : json();
    std::string library = work.empty() ? item["library"].get<std::string>() : wanted.value("library", "main");
    std::vector<std::string> here;
    if (!collection.empty()) {
        library = get("collection", collection)["library"];
        here = with_children(collection);
    }
    OpenAlex service(fetch, wanted.value("key", ""), db_.setting("openalex_url"));
    if (work.empty()) work = service.find(item);
    json out = service.citations(work, wanted);
    const auto known = known_works(library);
    json works = json::array();
    for (auto& found : out["works"]) {
        if (const auto same = known(found["record"])) {
            const json& places = (*same)["collections"];
            if (collection.empty() || std::ranges::any_of(here, [&](auto& id) {
                    return std::find(places.begin(), places.end(), id) != places.end();
                }))
                continue;
            found["item"] = {{"id", (*same)["id"]}, {"citekey", (*same)["citekey"]}};
        }
        works.push_back(found);
    }
    out["left_out"] = out["works"].size() - works.size();
    out["works"] = works;
    return out;
}

// ---------- Importing ----------

static json combined(const json& weaker, const json& stronger) {
    json out = weaker;
    out.update(stronger);
    return out;
}

static json suggestion_list(const Identified& found) {
    json out = json::array();
    for (auto& s : found.suggestions) {
        json entry{{"id", s.id}, {"type", s.record["type"]}, {"similarity", std::round(s.title * 100) / 100}};
        for (auto name : {"title", "author", "date", "journal"})
            if (s.record["fields"].contains(name)) entry[name] = s.record["fields"][name];
        out.push_back(entry);
    }
    return out;
}

// It was here already, but still goes where the user wants it.
json Engine::placed(const json& item, const json& defaults) {
    json changes = json::array();
    for (std::string list : {"collections", "tags"})
        for (auto& entry : defaults.value(list, json::array()))
            changes.push_back({{"path", "/" + list}, {"add", entry}});
    return changes.empty() ? item : edit("item", item["id"], changes);
}

json Engine::import_item(const json& source, const json& defaults, bool again, bool later) {
    const std::string library = defaults.value("library", "main");
    json item = defaults, attached = json::array();
    const json given = defaults.value("fields", json::object());  // what the user typed always wins
    Identified found;
    std::string title;
    if (source.contains("file")) {
        const json file = source["file"];
        const std::string hash = file.at("hash"), name = file.at("name");
        if (!files_.has(hash)) throw Error("not_found", "upload the content first");
        if (!again)
            for (auto& other : db_.find("item", "json LIKE ?", {"%\"hash\":\"" + hash + "\"%"}))
                if (!other.value("trashed", false) && other["library"] == library)
                    return {{"status", "exists"}, {"item", placed(other, defaults)}};
        attached.push_back(file);
        title = fs::path(name).stem();
        const Fetch nobody = [](const std::string&, const Headers&) { return Response{}; };
        found = identify(hash, name, title, later ? nobody : remembering(true));
    } else {
        const std::string text = source.value("id", "");
        const json offered = source.value("record", json());  // from a list of citations
        const auto id = Lookup::recognize(text);
        if (!id && offered.is_null())
            throw Error("invalid", "this is neither a file nor a DOI, arXiv ID or ISBN: " + text);
        if (!offered.is_null()) {
            found.match = Found{{{"type", offered.at("type")}, {"fields", offered.at("fields")}}, text};
            if (const auto same = again ? std::nullopt : known_works(library)(offered))
                return {{"status", "exists"}, {"item", placed(*same, defaults)}};
        }
        if (id) try {
                found.match = Lookup(fetch).by_id(*id);
                for (auto name : {"abstract", "eprint", "archiveprefix"})
                    if (offered.is_object() && offered["fields"].contains(name))
                        found.match->record["fields"].emplace(name, offered["fields"][name]);
            } catch (const Error&) {
                if (offered.is_null()) throw;  // else what is known has to do
            }
    }
    if (found.match) {
        item["fields"] = combined(found.match->record["fields"], given);
        if (!item.contains("type")) item["type"] = found.match->record["type"];
        const auto same = again              ? std::nullopt
                          : attached.empty() ? known_works(library)(item)
                                             : home_of(item, library, "");
        if (same) {
            if (attached.empty()) return {{"status", "exists"}, {"item", placed(*same, defaults)}};
            // Typical after importing a .bib file: the item is there and waits for its PDF. If it has one,
            // this is another version of the work.
            if (std::ranges::any_of((*same)["files"], [](auto& f) { return f["role"] == "main"; }))
                attached[0]["role"] = "attachment";
            add_file((*same)["id"], attached[0]);
            return {{"status", "attached"}, {"item", placed(get("item", (*same)["id"]), defaults)}};
        }
        return {{"status", "found"}, {"item", create("item", item, attached)}};
    }
    item["fields"] = combined({{"title", title}}, given);
    const bool looked = !found.suggestions.empty() || !found.complete || db_.setting("lookup") != "off";
    if (!looked || !given.empty()) return {{"status", "added"}, {"item", create("item", item, attached)}};
    return write([&]() -> json {
        const std::string status = !found.complete             ? "retry"
                                   : found.suggestions.empty() ? "unknown"
                                                               : "unsure";
        // This key comes from a guessed title. It is made again when the item is identified.
        if (!item.contains("citekey")) {
            item["citekey"] = free_citekey(make_citekey(item["fields"]), "");
            item["lookup"]["citekey"] = item["citekey"];
        }
        if (again) item["lookup"]["separate"] = true;
        item["lookup"]["status"] = status;
        item["lookup"]["suggestions"] = suggestion_list(found);
        return {{"status", status}, {"item", create("item", item, attached)}};
    });
}

// Puts a found record into an item. `replace`: its details win over what is there.
json Engine::apply(const std::string& ref, const json& record, bool replace) {
    return write([&] {
        json item = get("item", ref);
        const json lookup = item.value("lookup", json::object());
        item["fields"] =
            replace ? combined(item["fields"], record["fields"]) : combined(record["fields"], item["fields"]);
        if (record["type"] != "other" && (replace || item["type"] == "other")) item["type"] = record["type"];
        // It came as a file whose details were only guessed, and now it turns out that the work was here
        // before.
        if (lookup.contains("citekey") && !lookup.value("separate", false) && !item.value("trashed", false))
            if (const auto same = home_of(item, item["library"], item["id"]))
                return merge_items(item["id"], (*same)["id"]);
        if (item["citekey"] == lookup.value("citekey", "")) item.erase("citekey");
        item.erase("lookup");
        return save("item", item);
    });
}

json Engine::look_up(const std::string& ref) {
    const json item = get("item", ref);
    const json& fields = item["fields"];
    auto field = [&](const char* name) {
        const json value = fields.value(name, json());
        return value.is_string() ? value.get<std::string>() : "";
    };
    const bool guessed = item.contains("lookup");
    const auto identified = [&](const json& record) -> json {
        const json saved = apply(item["id"], record, guessed);
        return {{"status", saved["id"] == item["id"] ? "found" : "attached"}, {"item", saved}};
    };
    for (const std::string& known : {field("doi"), field("eprint"), field("isbn")})
        if (const auto id = Lookup::recognize(known)) return identified(Lookup(fetch).by_id(*id).record);

    const Fetch services = remembering();
    Identified found;
    std::string title;
    for (auto& file : item["files"])
        if (file["role"] == "main" && !found.match)
            found = identify(current_versions(file).back()["hash"], file["name"], title, services, true);
    if (!found.match && !guessed && !field("title").empty()) {
        // The item itself says what it is, just as the first page of a PDF would.
        Clues clues;
        clues.titles = {field("title")};
        clues.lines = {{2, fold(field("title"))}};
        clues.usual_size = 1;
        clues.front = fold(text(fields.value("author", json())));
        const Identified by_title = Lookup(services).identify(clues);
        if (by_title.match || found.suggestions.empty()) found = by_title;
    }
    if (found.match) return identified(found.match->record);
    const std::string status = !found.complete ? "retry" : found.suggestions.empty() ? "unknown" : "unsure";
    return write([&]() -> json {
        json now = get("item", item["id"]);
        now["lookup"]["status"] = status;
        now["lookup"]["suggestions"] = suggestion_list(found);
        return {{"status", status}, {"item", now == item ? item : save("item", now)}};
    });
}

json Engine::accept(const std::string& ref, const std::string& id) {
    if (!id.empty()) {
        const auto known = Lookup::recognize(id);
        if (!known) throw Error("invalid", "this is no DOI, arXiv ID or ISBN: " + id);
        return apply(ref, Lookup(fetch).by_id(*known).record, true);
    }
    return write([&] {
        json item = get("item", ref);
        if (item.erase("lookup") == 0) return item;
        return save("item", item);
    });
}

// ---------- Work in the background ----------

json Engine::work_status() { return index_.tasks(); }

bool Engine::work(int limit) {
    std::optional<FileLock> alone;
    try {
        alone.emplace(data_ / "cache" / "work.lock", FileLock::exclusive_soon);
    } catch (const Error&) {
        return false;  // another process is at it
    }
    try {
        remove_unfinished();
    } catch (const std::exception&) {  // it is still going on
    }
    for (int done = 0; done < limit; ++done) {
        try {
            require_place();
        } catch (const Error&) {
            break;  // others go on with what is there now
        }
        catch_up();
        const auto task = index_.next_task();
        if (!task) break;
        const std::string item = (*task)["item"], key = (*task)["key"];
        try {
            if ((*task)["kind"] == "text") {
                if (!documents_.has_text(key)) documents_.extract(key, (*task)["name"], languages());
                index_.refresh(item);
            } else if ((*task)["kind"] == "passages") {
                prepare(get("item", item), key);
                index_.refresh(item);
            } else if (look_up(item)["status"] == "retry") {
                index_.postpone(*task, 3600);
            }
        } catch (const std::exception& e) {
            std::fprintf(stderr, "bibterm-engine: %s\n", e.what());
            index_.postpone(*task, 3600);
            // Usually the AI server is off, and then it is of no use to try all the others now.
            if ((*task)["kind"] == "passages") index_.postpone_all("passages", 600);
        }
    }
    return true;
}

}  // namespace bt
