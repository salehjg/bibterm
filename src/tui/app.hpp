#pragma once
// The full-screen frontend: collections on the left, a list on the right with details below, and one line for
// messages and input. It knows nothing about terminals and threads; main.cpp has these, and tests replace
// them.

#include <deque>
#include <ftxui/component/component_base.hpp>

#include "client/client.hpp"
#include "tui/box.hpp"
#include "tui/list.hpp"
namespace bt {

using Job = std::function<Done(Client&)>;  // runs beside it, because the engine may take a while

struct Outside {
    // A job with a tag replaces a waiting one with the same tag.
    std::function<void(const std::string& tag, Job)> work;
    // For jobs that take long. They have a connection of their own, and App::finished is called after each.
    std::function<void(Job)> work_slowly;
    std::function<void(Done)> post;                // from a job that goes on
    std::function<void(Done)> on_terminal;         // for programs that need the terminal, such as an editor
    std::function<void(const std::string&)> copy;  // to the clipboard
    std::function<void(const std::string&)> show;  // a file or web page, in its usual program
    std::function<void()> quit;
    std::function<void(const json& connection)> restart;  // the whole program, with another connection
    std::function<bool()> busy = [] { return false; };
};

// What the list of items shows.
struct Place {
    std::string name, query, library = "main", collection = "";  // `collection` is an ID, or empty
};

class Collections;
class Items;

class App {
  public:
    // `connection` as for Client; `command` is bibterm, with what it needs to reach the same engine.
    App(Outside outside, json connection, std::string command);
    bool event(const ftxui::Event& event);
    ftxui::Element draw(int width, int height);

    // Runs a job and returns what to do after it. An error becomes a message. A lost connection is opened
    // again for the next job.
    Done perform(std::unique_ptr<Client>& client, const json& connection, const Job& job);

    void work(const std::string& tag, Job job) { outside_.work(tag, std::move(job)); }
    // For what asks services on the internet. Everything else goes on; the top line shows `what` until it is
    // done.
    void work_slowly(const std::string& what, Job job);
    void finished() {
        running_.pop_front();
        progress_.clear();
    }
    void tell_progress(const std::string& text);  // from a slow job
    void on_terminal(Done action);
    // Lets the user edit a file and returns whether that worked. If no editor is known, it asks for one
    // first.
    void edit_file(const std::string& path, std::function<void(bool worked)> then);
    void ask_for_editor(Done then);
    // To the clipboard and into a new file in /tmp, and says so. `thing` is what one of them is.
    void copy(const std::vector<std::string>& all, const std::string& thing,
              const std::string& between = "\n", const std::string& remark = "", bool problem = false);
    void show(const std::string& what) { outside_.show(what); }
    void say(const std::string& message, bool problem = false);
    void ask(const std::string& question, Done yes);
    // Asks for something to be typed. `choices` can suggest how to go on, such as paths().
    void prompt(const std::string& label, const std::string& text,
                std::function<void(const std::string&)> enter,
                std::function<std::vector<Choice>(const std::string&)> choices = nullptr);
    void open_palette();
    bool is_local() const { return !connection_.contains("ssh") && !connection_.contains("socket"); }
    std::vector<Choice> library_commands();  // what concerns the library as a whole
    const json& connection() const { return connection_; }
    void add_folder(const fs::path& folder, const json& defaults, const std::string& place);  // all its PDFs
    void stop_adding();
    void back_up(const std::string& folder);  // if empty: where it went the last time
    void check(bool repair, bool from_backup);
    void clean_up();
    void move_to(const std::string& folder);
    void switch_to(const std::string& folder);
    std::vector<Choice> everything(const std::string& typed);  // what the palette shows
    void go_to(const Place& place);                            // the list of items shows it
    const Place& place() const { return place_; }
    void focus_items() { on_the_left_ = false; }
    void open(std::shared_ptr<List> list);  // on top of the others
    void close();                           // back to the one below
    void close(const List& list);           // if it is still open
    size_t close_all(
        const List& present);  // back to the items; returns how much was marked in the other lists
    void changed();            // something in the data is different now
    void replaced();           // another program has deleted or replaced everything
    List& list();              // where the keys go
  private:
    bool act(Action action);
    std::string why_not(Action action);
    std::vector<Choice> commands();
    std::vector<Choice> copies();
    void copy_paths(const std::vector<Row>& items);  // of their PDFs, which are fetched first
    void run_command(const std::string& command);
    void create(const std::string& kind, const json& record);
    struct Adding;
    void add_next(std::shared_ptr<Adding> adding);
    std::shared_ptr<List> added_page(const Adding& adding);
    void connect(const json& connection);
    void delete_everything();
    void leave();
    void used(const std::string& name);
    ftxui::Element hints(int width);

    Outside outside_;
    json connection_;
    std::string command_;
    std::shared_ptr<Collections> collections_;
    std::shared_ptr<Items> items_;
    std::vector<std::shared_ptr<List>> opened_;        // on top of the items
    bool on_the_left_ = true, from_the_left_ = false;  // where the keys go, and went before a list was opened
    Place place_;
    std::weak_ptr<Adding> adding_;     // of a folder, as long as it goes on
    std::string reminder_;             // of files that are not uploaded, and of backups
    std::deque<std::string> running_;  // slow jobs, in their order
    std::string progress_;             // of the first one
    std::string message_;
    bool problem_ = false;
    std::unique_ptr<Box> box_;         // while something is typed
    std::vector<std::string> recent_;  // names of what was used last in the palette
    Done yes_;                         // while a question waits for its answer
};

}  // namespace bt
