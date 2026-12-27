// Moving the data folder. Everything is copied and checked beside its new place while others go on working.
// Only the last step keeps them waiting: it adds what has changed meanwhile, gives the copy its name, and
// leaves a sign in the old folder, so that nobody writes there any more. Whenever this stops, exactly one of
// the two folders is in use.

#include <fstream>
#include <optional>

#include "engine/engine.hpp"
#include "engine/location.hpp"

namespace bt {

static bool inside(const fs::path& inner, const fs::path& outer) {
    const fs::path relative = inner.lexically_relative(outer);
    return !relative.empty() && *relative.begin() != "..";
}

// A damaged content is copied, too, as it is: nothing is lost by moving.
static void copy_content(const FileStore& from, const FileStore& to, const std::string& hash) {
    if (to.has(hash)) return;
    if (from.intact(hash)) {
        std::ifstream in(from.path(hash), std::ios::binary);
        FileStore::Writer writer(to);
        std::string piece(1 << 20, '\0');
        while (in.read(piece.data(), static_cast<std::streamsize>(piece.size())), in.gcount() > 0)
            writer.write(std::string_view(piece.data(), static_cast<size_t>(in.gcount())));
        if (writer.finish() == hash) return;
    }
    fs::create_directories(to.path(hash).parent_path());
    fs::copy_file(from.path(hash), to.path(hash), fs::copy_options::overwrite_existing);
}

static const std::string kUnfinished = ".moving-", kNote = "cache/moving.json";

bool Engine::has_unfinished() const { return fs::exists(data_ / kNote); }

void Engine::remove_unfinished() {
    if (!has_unfinished()) return;
    const FileLock alone(data_ / kMoveLock, FileLock::exclusive_soon);  // throws if a move is going on
    if (!has_unfinished()) return;
    const fs::path folder = json::parse(read_file(data_ / kNote)).at("folder").get<std::string>();
    const std::string name = folder.filename();
    if (name.starts_with('.') && name.find(kUnfinished) != name.npos) fs::remove_all(folder);
    fs::remove(data_ / kNote);
}

// Others may write as fast as this copies, so it does not wait for a moment without changes: it stops as soon
// as it no longer gets closer, and leaves the rest to the last step.
void Engine::follow(Engine& from) {
    for (int64_t before = INT64_MAX;;) {
        const int64_t behind = from.last_change() - last_change();
        if (behind == 0 || behind >= before) return;
        before = behind;
        adopt_changes(from, from.last_change());
    }
}

void Engine::adopt_changes(Engine& from, int64_t until) {
    while (db_.last_change() < until) {
        const auto changes = from.db_.changes(db_.last_change(), 1000);
        if (changes.empty()) break;
        for (auto& change : changes) {
            const json record = json::parse(change.record);
            if (change.kind == "item" && record.is_object())
                for (auto& file : record.value("files", json::array()))
                    for (auto& version : file["versions"])
                        if (from.files_.has(version["hash"]))
                            copy_content(from.files_, files_, version["hash"]);
        }
        Transaction transaction(db_.sql);
        for (auto& change : changes) {
            db_.restore_change(change);
            db_.restore_record(change);
        }
        transaction.commit();
    }
    catch_up();
}

json Engine::move(const fs::path& target, const Progress& progress) {
    const fs::path data = fs::canonical(data_);
    std::error_code error;
    if (fs::exists(target) && !(fs::is_directory(target, error) && fs::is_empty(target, error)))
        throw Error("invalid", target.string() + " already contains something; choose a new folder");
    if (inside(fs::weakly_canonical(target), data) || inside(data, fs::weakly_canonical(target)))
        throw Error("invalid", "the new folder cannot be inside the present one, and must not contain it");
    fs::create_directories(target.parent_path());
    remove_unfinished();
    const FileLock alone(data_ / kMoveLock, FileLock::exclusive_soon);
    const uint64_t needed = describe_data(data_)["bytes"], free = fs::space(target.parent_path()).available;
    if (needed + needed / 20 > free)
        throw Error("failed", "there is not enough free space for a copy on that disk");

    // The hidden folder beside the target is noted, so that it can be removed if this is killed.
    const fs::path partial =
        target.parent_path() / ("." + target.filename().string() + kUnfinished + new_id());
    write_file(data_ / kNote, json{{"folder", partial.string()}}.dump() + "\n");
    json result;
    try {
        std::optional<Engine> copy(std::in_place, partial);
        const fs::path database = partial / "snapshot.db";
        const json manifest = snapshot(database);
        size_t done = 0;
        for (auto& file : manifest["files"]) {
            copy_content(files_, copy->files_, file["hash"]);
            if (!progress(++done, manifest["files"].size())) throw Error("failed", "moving was stopped");
        }
        // These could be made again, but reading and recognizing all documents takes long.
        for (auto name : {"text", "languages"})
            if (fs::exists(data_ / "cache" / name))
                fs::copy(data_ / "cache" / name, partial / "cache" / name,
                         fs::copy_options::recursive | fs::copy_options::skip_existing);
        copy->passages_.replace_by(passages_);
        copy->restore(database);
        fs::remove(database);
        if (fs::exists(data_ / "last-backup.json"))
            fs::copy_file(data_ / "last-backup.json", partial / "last-backup.json");
        copy->follow(*this);

        const json found = copy->check(false);  // reads everything again
        for (auto& lost : found["lost"])        // what was lost before the move does not count
            if (files_.intact(lost["hash"]))
                throw Error("failed", "a file was not copied correctly; try again");
        if (found["problems"].size() > found["lost"].size())
            throw Error("damaged", text(found["problems"][0]["problem"]) +
                                       ". First let bibterm check and repair the present folder");
        result = {{"path", target.string()},
                  {"items", found["items"]},
                  {"files", found["files"]},
                  {"lost", found["lost"].size()}};

        copy->follow(*this);
        Transaction others_wait(db_.sql);
        copy->adopt_changes(*this, last_change());
        if (copy->last_change() != last_change())
            throw Error("failed", "the copy is not complete; try again");
        copy.reset();
        finish_move(partial, target);
    } catch (...) {
        fs::remove_all(partial, error);
        fs::remove(data_ / kNote, error);
        throw;
    }
    fs::remove(data_ / kNote, error);
    return result;
}

void Engine::finish_move(const fs::path& partial, const fs::path& target) {
    sync_folder(partial);
    if (fs::exists(target)) fs::remove(target);  // it is empty
    fs::rename(partial, target);
    sync_folder(target.parent_path());
    write_file(data_ / kMoved, json{{"to", target.string()}, {"time", now()}}.dump(2) + "\n");
}

}  // namespace bt
