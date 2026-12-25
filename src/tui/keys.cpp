#include "tui/keys.hpp"

#include <algorithm>

namespace bt {

using ftxui::Event;

const std::vector<Binding>& bindings() {
    static const std::vector<Binding> all{
        {Action::down, {Event::j, Event::ArrowDown}, "j ↓", "down", "Down"},
        {Action::up, {Event::k, Event::ArrowUp}, "k ↑", "up", "Up"},
        {Action::page_down,
         {Event::CtrlD, Event::PageDown, Event::CtrlF},
         "^D PgDn",
         "page down",
         "A page down"},
        {Action::page_up, {Event::CtrlU, Event::PageUp, Event::CtrlB}, "^U PgUp", "page up", "A page up"},
        {Action::top, {Event::g, Event::Home}, "g Home", "top", "To the first line"},
        {Action::bottom, {Event::G, Event::End}, "G End", "end", "To the last line"},
        {Action::into,
         {Event::l, Event::ArrowRight, Event::Return},
         "l → Enter",
         "in",
         "Go in: a collection, the files of an item, or its web page if it has none; open a file; take a "
         "choice"},
        {Action::back, {Event::h, Event::ArrowLeft}, "h ←", "back", "Back to where you came from"},
        {Action::pane, {Event::Tab}, "Tab", "other side", "Between the collections and the list"},
        {Action::search, {Event::Character('/')}, "/", "search", "Search in this list"},
        {Action::mark,
         {Event::Character(' ')},
         "Space",
         "mark",
         "Mark or unmark; actions then use all marked lines"},
        {Action::mark_all, {Event::v}, "v", "mark all", "Mark all lines, or none"},
        {Action::clear, {Event::Escape}, "Esc", "clear", "Forget the marks, then the search, then go back"},
        {Action::sort, {Event::s}, "s", "sort", "Choose how this list is sorted"},
        {Action::reload, {Event::r, Event::F5}, "r F5", "reload", "Load again"},
        {Action::details_down, {Event::J}, "J", "details down", "Scroll the details down"},
        {Action::details_up, {Event::K}, "K", "details up", "Scroll the details up"},
        {Action::open, {Event::o}, "o", "open", "Open the file or web page in its usual program"},
        {Action::files, {Event::f}, "f", "files", "The files and notes of this item, also to attach some"},
        {Action::note, {Event::n}, "n", "note", "Write a note in your editor"},
        {Action::edit, {Event::e}, "e", "edit", "Edit the fields in your editor, or rename a collection"},
        {Action::tag, {Event::t}, "t", "tags", "Add tags, or remove them with - in front"},
        {Action::add,
         {Event::a},
         "a",
         "add",
         "Add here: a DOI or file, the marked works, an attachment, a collection"},
        {Action::put, {Event::p}, "p", "put into", "Put into a collection"},
        {Action::remove, {Event::d, Event::Delete}, "d Del", "remove", "Take out of here, or into the trash"},
        {Action::undo, {Event::u}, "u", "undo", "Undo the last change to this item"},
        {Action::citing,
         {Event::c},
         "c",
         "cited by",
         "Works that cite this one; also in a list of such works, as deep as you like"},
        {Action::references, {Event::C}, "C", "cites", "Works that this one cites"},
        {Action::identify, {Event::i}, "i", "identify", "Find out what this item is"},
        {Action::copy, {Event::y}, "y", "copy key", "Copy the citation key, or the DOI of a work"},
        {Action::upload, {Event::w}, "w", "upload", "Upload the files you changed"},
        {Action::command,
         {Event::Character(':')},
         ":",
         "command",
         "Any bibterm command; % is the current item"},
        {Action::help, {Event::Character('?'), Event::F1}, "? F1", "help", "All keys"},
        {Action::quit,
         {Event::q, Event::F10, Event::CtrlC},
         "q F10",
         "close",
         "Close this list; at the first one, quit"}};
    return all;
}

const Binding& binding(Action action) { return *std::ranges::find(bindings(), action, &Binding::action); }

Action action_for(const Event& event) {
    for (auto& b : bindings())
        if (std::ranges::find(b.events, event) != b.events.end()) return b.action;
    return Action::none;
}

}  // namespace bt
