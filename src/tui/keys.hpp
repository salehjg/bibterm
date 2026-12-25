#pragma once
// What the keys do. This table is the only place that says so: every list uses it, and the help and the line
// at the bottom are made from it.

#include <ftxui/component/event.hpp>
#include <string>
#include <vector>

namespace bt {

enum class Action {
    none,
    down,
    up,
    page_down,
    page_up,
    top,
    bottom,
    into,
    back,
    pane,
    search,
    mark,
    mark_all,
    clear,
    sort,
    reload,
    open,
    files,
    note,
    edit,
    tag,
    add,
    put,
    remove,
    undo,
    citing,
    references,
    identify,
    copy,
    upload,
    details_down,
    details_up,
    command,
    help,
    quit
};

struct Binding {
    Action action;
    std::vector<ftxui::Event> events;
    std::string keys;   // as shown to the user
    std::string label;  // a word for the line at the bottom
    std::string help;
};

const std::vector<Binding>& bindings();
const Binding& binding(Action action);
Action action_for(const ftxui::Event& event);

}  // namespace bt
