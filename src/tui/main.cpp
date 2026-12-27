// The full-screen frontend: the terminal, and the threads that talk to the engine.

#include <unistd.h>

#include <CLI11.hpp>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/screen/terminal.hpp>
#include <iostream>
#include <mutex>
#include <thread>

#include "client/display.hpp"
#include "client/editing.hpp"
#include "tui/app.hpp"

using namespace bt;

namespace {

// Jobs that wait for the engine, which does one after the other.
class Queue {
  public:
    void add(const std::string& tag, Job job) {
        const std::lock_guard lock(mutex_);
        if (!tag.empty()) std::erase_if(jobs_, [&](auto& waiting) { return waiting.first == tag; });
        jobs_.emplace_back(tag, std::move(job));
        ready_.notify_one();
    }
    Job next() {
        std::unique_lock lock(mutex_);
        working_ = false;
        ready_.wait(lock, [&] { return !jobs_.empty(); });
        working_ = true;
        Job job = std::move(jobs_.front().second);
        jobs_.pop_front();
        return job;
    }
    bool busy() {
        const std::lock_guard lock(mutex_);
        return working_ || !jobs_.empty();
    }

  private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::pair<std::string, Job>> jobs_;
    bool working_ = false;
};

// What the threads have for the interface. The screen drops messages while it is not there, such as at the
// start and while an editor has the terminal, so they wait here.
class Mailbox {
  public:
    explicit Mailbox(ftxui::ScreenInteractive& screen) : screen_(screen) {}
    void put(Done done) {
        const std::lock_guard lock(mutex_);
        waiting_.push_back(std::move(done));
        if (open_) screen_.PostEvent(ftxui::Event::Custom);
    }
    std::vector<Done> take() {
        const std::lock_guard lock(mutex_);
        return std::exchange(waiting_, {});
    }
    void open() {  // the screen is there
        const std::lock_guard lock(mutex_);
        if (open_ || ended_) return;
        open_ = true;
        if (!waiting_.empty()) screen_.PostEvent(ftxui::Event::Custom);
    }
    void close(bool for_good = false) {
        const std::lock_guard lock(mutex_);
        open_ = false;
        ended_ = for_good;
    }

  private:
    ftxui::ScreenInteractive& screen_;
    std::mutex mutex_;
    std::vector<Done> waiting_;
    bool open_ = false, ended_ = false;
};

// Terminals that know this sequence put the text into the clipboard, also through ssh.
void copy_to_clipboard(const std::string& text) {
    static const char* digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < text.size(); i += 3) {
        uint32_t bits = 0;
        for (size_t j = 0; j < 3; ++j)
            bits = bits << 8 | (i + j < text.size() ? static_cast<uint8_t>(text[i + j]) : 0);
        for (size_t j = 0; j < 4; ++j) out += i + j <= text.size() ? digits[bits >> (18 - 6 * j) & 63] : '=';
    }
    std::cout << "\033]52;c;" << out << "\a" << std::flush;
    // Others, such as those of GNOME, ignore it. On a desktop, one of these programs does the same.
    FILE* program = popen(
        "{ if [ -n \"$WAYLAND_DISPLAY\" ]; then wl-copy; elif [ -n \"$DISPLAY\" ]; then "
        "xclip -selection clipboard || xsel --clipboard --input; fi; } >/dev/null 2>&1",
        "w");
    if (!program) return;
    std::fwrite(text.data(), 1, text.size(), program);
    pclose(program);
}

}  // namespace

int main(int argc, char** argv) {
    CLI::App options{"bibterm-tui: bibterm on the whole screen. Press ? for the keys."};
    options.set_version_flag("--version", BIBTERM_VERSION);
    std::string data;
    options.add_option("--data", data, "Data folder on the engine's machine");
    CLI11_PARSE(options, argc, argv);
    if (!isatty(0) || !isatty(1)) {
        std::cerr << "bibterm-tui needs a terminal; for scripts there is bibterm\n";
        return 1;
    }
    try {
        json connection = saved_connection();
        if (!data.empty()) connection["data"] = data;
        auto client =
            std::make_unique<Client>(connection);  // if this fails, the message should stay on the screen

        std::error_code error;
        const fs::path beside = fs::read_symlink("/proc/self/exe", error).parent_path() / "bibterm";
        std::string command = fs::exists(beside) ? "'" + beside.string() + "'" : "bibterm";
        if (!data.empty()) command += " --data '" + data + "'";

        auto screen = ftxui::ScreenInteractive::FullscreenAlternateScreen();
        screen.TrackMouse(false);  // so that text can be selected as usual
        screen.ForceHandleCtrlC(false);
        screen.ForceHandleCtrlZ(false);
        Queue queue, slow_queue;
        Mailbox mailbox(screen);
        const auto on_terminal = [&](const Done& action) {
            mailbox.close();
            screen.WithRestoredIO(action)();
        };
        Outside outside;
        outside.work = [&](const std::string& tag, Job job) { queue.add(tag, std::move(job)); };
        outside.work_slowly = [&](Job job) { slow_queue.add("", std::move(job)); };
        outside.post = [&](Done done) { mailbox.put(std::move(done)); };
        outside.on_terminal = on_terminal;
        outside.copy = copy_to_clipboard;
        outside.show = [](const std::string& what) { start("xdg-open", what); };
        outside.quit = [&] {
            mailbox.close(true);
            screen.Exit();
        };
        json next;
        outside.restart = [&](const json& other) {
            next = other;
            outside.quit();
        };
        outside.busy = [&] { return queue.busy(); };
        App app(outside, connection, command);
        const json data_id = client->about()["data"];

        std::thread([&] {
            for (;;) mailbox.put(app.perform(client, connection, queue.next()));
        }).detach();
        std::thread([&] {
            std::unique_ptr<Client> another;
            for (;;) {
                const Done done = app.perform(another, connection, slow_queue.next());
                mailbox.put([&app, done] {
                    app.finished();
                    done();
                });
            }
        }).detach();
        std::thread([&] {  // what other clients change
            std::unique_ptr<Client> watching;
            json seen{{"timeout", 0}};
            for (;;) {
                try {
                    if (!watching) watching = std::make_unique<Client>(connection);
                    if (watching->about()["data"] != data_id) return mailbox.put([&] { app.replaced(); });
                    const json news = watching->call("changes.wait", seen);
                    if (!news["changes"].empty()) mailbox.put([&] { app.changed(); });
                    seen = {{"after", news["last"]}, {"timeout", 3600}};
                } catch (const std::exception&) {
                    watching.reset();
                    std::this_thread::sleep_for(std::chrono::seconds(5));
                }
            }
        })
            .detach();
        const auto draw = [&] {
            mailbox.open();
            const auto size = ftxui::Terminal::Size();
            return app.draw(size.dimx, size.dimy);
        };
        const auto handle = [&](const ftxui::Event& event) {
            if (event == ftxui::Event::CtrlZ) {
                on_terminal([] { raise(SIGTSTP); });
                return true;
            }
            if (event != ftxui::Event::Custom) return app.event(event);
            for (auto& done : mailbox.take()) done();
            return true;
        };
        screen.Loop(ftxui::CatchEvent(ftxui::Renderer(draw), handle));
        std::cout << std::flush;
        if (!next.is_null()) {  // a new start is the simplest way to change everything at once
            std::vector<std::string> arguments{argv[0]};
            if (!data.empty() && next.contains("data")) {  // only for this start, as before
                arguments.push_back("--data");
                arguments.push_back(next["data"]);
            } else {
                save_connection(next);
            }
            std::vector<char*> pointers;
            for (auto& argument : arguments) pointers.push_back(argument.data());
            pointers.push_back(nullptr);
            execv("/proc/self/exe", pointers.data());
        }
        std::_Exit(0);  // the threads may still wait for the engine, which ends when this does
    } catch (const std::exception& e) {
        std::cerr << "bibterm-tui: " << e.what() << "\n";
        return 1;
    }
}
