#include "tui/app.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/screen/string.hpp>

#include "client/editing.hpp"
#include "client/library.hpp"
#include "tui/places.hpp"

namespace bt {

using namespace ftxui;

App::App(Outside outside, json connection, std::string command)
    : outside_(std::move(outside)),
      connection_(std::move(connection)),
      command_(std::move(command)),
      collections_(std::make_shared<Collections>(*this)),
      items_(std::make_shared<Items>(*this)) {
    for (const std::string name : remembered("palette", json::array())) recent_.push_back(name);
    if (const json message = remembered("message"); message.is_string()) {  // from before a restart
        say(message);
        remember("message", nullptr);
    }
    changed();
}

Done App::perform(std::unique_ptr<Client>& client, const json& connection, const Job& job) {
    try {
        if (!client) client = std::make_unique<Client>(connection);
        return job(*client);
    } catch (const Error& e) {
        if (e.code == "unreachable") client.reset();
        return [this, message = std::string(e.what())] { say(message, true); };
    } catch (const std::exception& e) {
        return [this, message = std::string(e.what())] { say(message, true); };
    }
}

// ---------- Places ----------

List& App::list() {
    if (on_the_left_) return *collections_;
    return opened_.empty() ? static_cast<List&>(*items_) : *opened_.back();
}

void App::go_to(const Place& place) {
    place_ = place;
    items_->restart();
}

void App::open(std::shared_ptr<List> list) {
    if (opened_.empty()) from_the_left_ = on_the_left_;
    on_the_left_ = false;
    opened_.push_back(list);
    list->load();
}

void App::close() {
    if (opened_.empty()) {
        on_the_left_ = true;
    } else {
        opened_.pop_back();
        on_the_left_ = opened_.empty() && from_the_left_;
    }
}

void App::close(const List& list) {
    if (!opened_.empty() && opened_.back().get() == &list) return close();
    std::erase_if(opened_, [&](auto& open) { return open.get() == &list; });
}

size_t App::close_all(const List& present) {
    size_t others = 0;
    for (auto& list : opened_)
        if (list.get() != &present) others += list->marked();
    opened_.clear();
    on_the_left_ = false;
    items_->show_all();
    return others;
}

void App::work_slowly(const std::string& what, Job job) {
    running_.push_back(what);
    outside_.work_slowly(std::move(job));
}

void App::tell_progress(const std::string& text) {
    outside_.post([this, text] { progress_ = text; });
}

void App::changed() {
    collections_->load();
    items_->load();
    work("reminder", [this](Client& client) -> Done {
        const Workspace workspace;
        size_t files = 0;
        for (auto& copy : workspace.copies()) files += workspace.changed(copy);
        std::string text = files ? std::to_string(files) + " edited files wait for w" : "";
        const json status = client.call("backup.status");
        const bool never = !status.contains("time");
        // A library that has just been started need not be backed up yet.
        if (never ? client.call("item.search", {{"limit", 0}})["total"] >= 10
                  : status["days"] > 7 && status["changes"] > 0)
            text += (text.empty() ? "" : "  ") + ("last backup: " + last_backup(status));
        return [this, text] { reminder_ = text; };
    });
}

// ---------- Input ----------

void App::say(const std::string& message, bool problem) {
    message_ = message;
    problem_ = problem;
}

void App::ask(const std::string& question, Done yes) {
    say(question + " y/n");
    yes_ = std::move(yes);
}

void App::prompt(const std::string& label, const std::string& text,
                 std::function<void(const std::string&)> enter,
                 std::function<std::vector<Choice>(const std::string&)> choices) {
    box_ = std::make_unique<Box>(
        Box::Options{.label = label, .text = text, .enter = std::move(enter), .choices = std::move(choices)});
}

bool App::event(const Event& event) {
    if (event == Event::CtrlP && !(box_ && box_->is_palette())) {
        open_palette();
        return true;
    }
    if (box_) {
        if (const auto then = box_->event(event)) {
            if (!box_->at_the_bottom() && !yes_) say("");  // a search may just have failed
            box_.reset();
            (*then)();
        }
        return true;
    }
    if (event == Event::Custom || event.is_mouse() || event.is_cursor_position()) return false;
    // Terminals also send answers of their own, which are not keys.
    const Action action = action_for(event);
    if (action == Action::none && !event.is_character()) return false;
    say("");
    if (yes_) {
        const Done yes = std::exchange(yes_, nullptr);
        if (event == Event::y) yes();
        return true;
    }
    if (action == Action::none) return false;
    if (const std::string reason = why_not(action); !reason.empty())
        say(binding(action).name + ": " + reason);
    else
        act(action);
    return true;
}

void App::leave() {
    if (running_.empty()) return outside_.quit();
    ask("Not finished yet: " + running_.front() + ". Quit anyway?", outside_.quit);
}

std::string App::why_not(Action action) {
    switch (action) {
        case Action::sort:
            return list().orders().empty() ? "this list has a fixed order" : "";
        case Action::into:
        case Action::open:
        case Action::files:
        case Action::note:
        case Action::edit:
        case Action::tag:
        case Action::add:
        case Action::put:
        case Action::remove:
        case Action::undo:
        case Action::citing:
        case Action::references:
        case Action::identify:
        case Action::copy:
            return list().why_not(action);
        default:
            return "";
    }
}

bool App::act(Action action) {
    List& here = list();
    const std::shared_ptr<List> self = here.shared_from_this();
    switch (action) {
        case Action::quit:
            if (!opened_.empty())
                close();
            else
                leave();
            return true;
        case Action::pane:
            on_the_left_ = !on_the_left_;
            return true;
        case Action::mark_all:  // from the left: all items of this collection
            on_the_left_ = false;
            return list().handle(action);
        case Action::help:
            open(std::make_shared<Help>(*this));
            return true;
        case Action::search: {
            const auto search = [self](const std::string& text) { self->search(text); };
            Box::Options options{.label = "/", .enter = search, .at_the_bottom = true};
            if (here.search_while_typing()) options.typing = search;
            options.cancel = [search, before = here.query()] { search(before); };
            box_ = std::make_unique<Box>(std::move(options));
            return true;
        }
        case Action::sort:
            open(std::make_shared<Orders>(*this, self));
            return true;
        case Action::palette:
            open_palette();
            return true;
        case Action::exit:
            leave();
            return true;
        case Action::upload:
            work("", [this](Client& client) -> Done {
                Workspace workspace;
                const Synced result = upload_all(client, workspace, false);
                std::string message;
                for (auto& m : result.messages) message += (message.empty() ? "" : "; ") + m;
                return [this, message, ok = result.complete] {
                    say(message.empty() ? "There is nothing to upload" : message, !ok);
                    changed();
                };
            });
            return true;
        default:
            break;
    }
    if (here.handle(action)) return true;
    if (action != Action::back) return false;
    if (!on_the_left_) close();
    return true;
}

void App::on_terminal(Done action) {
    outside_.on_terminal([this, action] {
        try {
            action();
        } catch (const std::exception& e) {
            say(e.what(), true);
        }
    });
}

void App::ask_for_editor(Done then) {
    const auto choices = [](const std::string& typed) {
        std::vector<Choice> out;
        for (auto& command : installed_editors())
            if (command.starts_with(typed)) out.push_back({.name = command, .text = command});
        return out;
    };
    box_ = std::make_unique<Box>(Box::Options{.label = "Which editor do you want to use? (asked only once)",
                                              .enter =
                                                  [this, then](const std::string& command) {
                                                      if (command.empty())
                                                          return say("This is not possible without an editor",
                                                                     true);
                                                      choose_editor(command);
                                                      then();
                                                  },
                                              .choices = choices,
                                              .take_first = true});
}

void App::edit_file(const std::string& path, std::function<void(bool worked)> then) {
    if (chosen_editor().empty()) return ask_for_editor([this, path, then] { edit_file(path, then); });
    bool worked = false;
    on_terminal([&] {
        std::printf("Editing with %s. This goes on when it is closed.\n", editor().c_str());
        run(editor(), path);
        worked = true;
    });
    then(worked);
}

// Everything that has no key of its own. In the command, % stands for the current item.
void App::run_command(const std::string& typed) {
    if (typed.empty()) return;
    std::string command = typed, key;
    if (const Row* row = items_->current()) key = row->data["citekey"];
    for (size_t at = 0; (at = command.find('%', at)) != command.npos; at += key.size())
        command.replace(at, 1, key);
    on_terminal([this, command] {
        std::printf("\033[1mbibterm %s\033[0m\n", command.c_str());
        try {
            run(command_ + " " + command + " #", "");
        } catch (const Error&) {  // it has said why
        }
        std::printf("\nEnter goes back ");
        std::fflush(stdout);
        for (int c = std::getchar(); c != '\n' && c != EOF;) c = std::getchar();
        changed();
    });
}

// ---------- Drawing ----------

// As many keys as fit; first the one that finds all the others.
Element App::hints(int width) {
    std::vector<Action> actions{Action::palette, Action::help};
    for (const Action action : list().actions()) actions.push_back(action);
    for (const Action action : {Action::search, Action::mark, Action::quit}) actions.push_back(action);
    Elements out;
    for (const Action action : actions) {
        const Binding& b = binding(action);
        const std::string key = " " + b.keys.substr(0, b.keys.find(' ')), label = " " + b.label + " ";
        width -= string_width(key + label);
        if (width < 0) break;
        out.push_back(words(key) | bold | color(Color::Cyan));
        out.push_back(words(label));
    }
    return hbox(std::move(out));
}

Element App::draw(int width, int height) {
    List& main = opened_.empty() ? static_cast<List&>(*items_) : *opened_.back();
    const bool narrow = width < 70;  // then only one side fits
    const int side = narrow ? width : std::min(width / 3, 32);
    Element right = main.draw(!on_the_left_, narrow ? width : width - side) | flex;
    if (Elements details = main.details(); !details.empty() && height >= 16)
        right = vbox({right, vbox(std::move(details)) | focusPosition(0, main.details_from) | yframe |
                                 borderStyled(ROUNDED, Color::GrayDark) |
                                 size(HEIGHT, EQUAL, std::min(height * 2 / 5, 16))});
    Elements sides;
    if (!narrow || on_the_left_)
        sides.push_back(collections_->draw(on_the_left_, side) | size(WIDTH, EQUAL, side));
    if (!narrow || !on_the_left_) sides.push_back(right | flex);
    Element line;
    if (box_ && box_->at_the_bottom())
        line = box_->draw(width, height);
    else
        line =
            (message_.empty() ? words("") : paragraph(message_)) | (problem_ ? color(Color::Red) : nothing);
    const std::string more =
        running_.size() > 1 ? " and " + std::to_string(running_.size() - 1) + " more" : "";
    Element all =
        vbox({hbox({words(" bibterm ") | inverted | bold, words(" " + where(connection_)), filler(),
                    words(reminder_ + " ") | color(Color::Yellow),
                    words(running_.empty() ? ""
                                           : running_.front() + " …" +
                                                 (progress_.empty() ? "" : " " + progress_) + more + " ") |
                        color(Color::Cyan),
                    words(outside_.busy() ? "… " : "  ")}),
              hbox(std::move(sides)) | flex, line, hints(width)});
    return box_ && !box_->at_the_bottom() ? dbox({all, box_->draw(width, height)}) : all;
}

}  // namespace bt
