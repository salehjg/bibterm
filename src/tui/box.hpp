#pragma once
// A box over the lists: a line to type in, and below it what fits. The command palette is one, and so is
// every question for a name or a path.

#include <ftxui/component/component_base.hpp>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bt {

using Done = std::function<void()>;  // runs in the interface

struct Choice {
    std::string name, help = "", keys = "";
    std::string also = "";     // other words that find it
    std::string why_not = "";  // empty if it works right now
    Done run = nullptr;        // what it does; or it only completes what is typed:
    std::string text = "";
};

// How well a choice fits what is typed; 0 if it does not. Every word must fit: "cib" and "by cit" both find
// "Cited by".
double fitness(const Choice& choice, const std::string& typed);
// These choices, the best first. Those that do not work right now come last.
std::vector<Choice> best(std::vector<Choice> choices, const std::string& typed);
// The files and folders that a path could go on with.
std::vector<Choice> paths(const std::string& typed);
std::string expanded(const std::string& path);  // ~/ is the home folder

class Box {
  public:
    struct Options {
        std::string label, text = "";
        std::function<void(const std::string&)> enter = nullptr;  // with what is typed
        std::function<std::vector<Choice>(const std::string&)> choices = nullptr;
        bool take_first = false;  // Enter takes the first choice; what is typed only counts if there is none
        bool at_the_bottom = false;
        std::function<void(const std::string&)> typing = nullptr;
        Done cancel = nullptr;
    };
    explicit Box(Options options);

    // Returns what to do once the box is closed, or nothing if it stays open.
    std::optional<Done> event(const ftxui::Event& event);
    ftxui::Element draw(int width, int height);
    bool at_the_bottom() const { return options_.at_the_bottom; }
    bool is_palette() const { return options_.take_first && !options_.enter; }

  private:
    void changed();
    void set(const std::string& text);
    void move(int lines);
    std::optional<Done> take(const Choice& choice);

    Options options_;
    std::string typed_, before_, message_;
    int place_ = 0;  // of the cursor in the text
    ftxui::Component input_;
    std::vector<Choice> choices_;
    int cursor_ = -1, page_ = 10;  // -1: no choice
};

}  // namespace bt
