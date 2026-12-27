#include "tui/list.hpp"

#include <algorithm>
#include <ftxui/screen/string.hpp>

#include "tui/app.hpp"

namespace bt {

using namespace ftxui;

// How high the list is, is only known after drawing it. These lines fill it up if it has grown.
constexpr size_t kMore = 100;

void List::move_to(size_t row) {
    row = rows_.empty() ? 0 : std::min(row, rows_.size() - 1);
    const bool other = row != cursor_;
    cursor_ = row;
    if (other) {
        details_from = 0;
        moved();
    }
    if (cursor_ + height() >= rows_.size() && rows_.size() < total_) more();
}

bool List::handle(Action action) {
    const size_t page = std::max<size_t>(height(), 2) - 1;
    switch (action) {
        case Action::down:
            move_to(cursor_ + 1);
            break;
        case Action::up:
            move_to(cursor_ - std::min<size_t>(cursor_, 1));
            break;
        case Action::page_down:
            move_to(cursor_ + page);
            break;
        case Action::page_up:
            move_to(cursor_ - std::min(cursor_, page));
            break;
        case Action::top:
            move_to(0);
            break;
        case Action::bottom:
            move_to(rows_.size());
            if (rows_.size() < total_) rest([this] { move_to(rows_.size()); });
            break;
        case Action::details_down:
            details_from += 3;
            break;
        case Action::details_up:
            details_from = std::max(details_from - 3, 0);
            break;
        case Action::reload:
            load();
            break;
        case Action::mark:
            if (const Row* row = current()) {
                if (marked_.erase(row->id) == 0) marked_.emplace(row->id, *row);
                move_to(cursor_ + 1);
            }
            break;
        case Action::mark_all:
            if (rows_.size() < total_ && rest([this] { mark_all(); })) break;
            mark_all();
            if (rows_.size() < total_)
                app_.say("Only the " + std::to_string(rows_.size()) + " that are loaded, of " +
                         std::to_string(total_) + "; G loads more");
            break;
        case Action::clear:
            if (!marked_.empty())
                marked_.clear();
            else if (!query_.empty())
                search("");
            else
                return act(Action::back);
            break;
        default:
            return act(action);
    }
    return true;
}

void List::mark_all() {
    if (std::ranges::all_of(rows_, [&](auto& row) { return marked_.contains(row.id); }))
        for (auto& row : rows_) marked_.erase(row.id);
    else
        for (auto& row : rows_) marked_.emplace(row.id, row);
}

void List::search(const std::string& query) {
    if (query == query_) return;
    query_ = query;
    cursor_ = top_ = 0;
    load();
}

Order List::order() const {
    const auto all = orders();
    const auto found = std::ranges::find(all, order_, &Order::id);
    return found != all.end() ? *found : all.empty() ? Order{} : all[0];
}

std::string List::order_text() const {
    return "by " + order().label + ", " + (reversed_ ? order().reversed : order().usual);
}

void List::sort_by(const std::string& id) {
    reversed_ = is_order(id) && !reversed_;
    order_ = id;
    cursor_ = top_ = 0;
    rows_.clear();
    load();
}

std::vector<Row> List::chosen() const {
    std::vector<Row> out;
    std::map<std::string, const Row*> hidden;  // by a search
    for (auto& [id, row] : marked_) hidden[id] = &row;
    for (auto& row : rows_)
        if (hidden.erase(row.id)) out.push_back(row);
    for (auto& [id, row] : hidden) out.push_back(*row);
    if (out.empty() && current()) out.push_back(*current());
    return out;
}

void List::show(std::vector<Row> rows, size_t total) {
    const std::string id = current() ? current()->id : "";
    rows_ = std::move(rows);
    total_ = total;
    const auto same = std::ranges::find(rows_, id, &Row::id);
    if (same != rows_.end()) cursor_ = static_cast<size_t>(same - rows_.begin());
    cursor_ = rows_.empty() ? 0 : std::min(cursor_, rows_.size() - 1);
    for (auto& row : rows_)  // marks refer to what is there now
        if (const auto mark = marked_.find(row.id); mark != marked_.end()) mark->second = row;
    if (same == rows_.end()) moved();
}

void List::show_matching(const std::vector<Row>& all) {
    std::vector<Row> rows;
    for (auto& row : all)
        if (lower(row.text + " " + row.note).find(lower(query_)) != std::string::npos) rows.push_back(row);
    show(rows, rows.size());
}

// The beginning of a text that fits, and … if it was longer. A Chinese character needs two places.
std::string fitted(const std::string& s, int width) {
    if (string_width(s) <= width) return s;
    std::string out;
    int used = 1;
    for (auto& glyph : Utf8ToGlyphs(s)) {
        used += string_width(glyph);
        if (used > width) break;
        out += glyph;
    }
    return out + "…";
}

// Title, year, authors and type, each in its own style. The line under the cursor is inverted, where colours
// would become backgrounds.
static Element columns(const Headline& head, int width, bool in_color, bool marked) {
    const int authors = std::clamp(width / 6, 8, 30), type = width >= 70 ? 16 : 10,
              title = width - authors - type - 12;
    auto cell = [&](const std::string& s, int places, Decorator style, Color own) {
        Element element = words(fitted(s, places)) | style | size(WIDTH, EQUAL, places + 2);
        return in_color ? element | color(own) : element;
    };
    return hbox(
        {cell(head.title, std::max(title, 8), bold, marked ? Color(Color::Yellow) : Color(Color::Default)),
         cell(head.year, 4, nothing, Color::Cyan), cell(head.authors, authors, italic, Color::Green),
         cell(head.type, type, nothing, Color::Magenta)});
}

Element List::draw(bool active, int width) {
    const bool drawn = box_.y_max > 0;  // before that, the height is not known
    if (cursor_ < top_) top_ = cursor_;
    if (drawn && cursor_ >= top_ + height()) top_ = cursor_ - height() + 1;
    top_ = std::min(top_, rows_.size() - std::min(rows_.size(), height()));  // no empty lines at the end
    const size_t end = std::min(rows_.size(), top_ + height() + kMore);
    int notes = 0;  // the widest one, so that the columns are straight
    for (size_t i = top_; i < end; ++i) notes = std::max(notes, string_width(rows_[i].note));
    const int inside = width - 5 - (width < 60 ? 0 : notes);  // without the frame and the mark
    Elements lines;
    for (size_t i = top_; i < end; ++i) {
        const Row& row = rows_[i];
        const bool marked = marked_.contains(row.id), here = i == cursor_;
        Element line = row.head ? columns(*row.head, inside, !(here && active), marked) : words(row.text);
        if (marked && !row.head) line = line | color(Color::Yellow);
        const std::string note = row.head && width < 60 ? "" : row.note + " ";
        line = hbox({words(marked            ? "● "
                           : here && !active ? "▸ "
                                             : "  ") |
                         color(Color::Yellow),
                     line | flex, words(note) | dim});
        lines.push_back(here && active ? line | inverted : line);
    }
    if (rows_.empty()) lines.push_back(words("  nothing here") | dim);
    // What changes comes first, because a long title may not fit.
    std::string head = " " + (rows_.empty() ? "0" : std::to_string(cursor_ + 1)) + "/" +
                       std::to_string(std::max(total_, rows_.size()));
    if (!marked_.empty()) head += "  ● " + std::to_string(marked_.size());
    if (!query_.empty()) head += "  /" + query_;
    head += "  " + title();
    Element body = vbox(std::move(lines)) | yframe | reflect(box_) | flex;
    // Drawn here and not with window(), whose colour would also be that of the text inside.
    const auto frame = active ? color(Color::Cyan) : color(Color::GrayDark);
    const auto across = [&](int places) {
        std::string out;
        while (places-- > 0) out += "─";
        return out;
    };
    head = fitted(head + " ", width - 2);
    return vbox({hbox({words("╭"), words(head) | (active ? bold : nothing),
                       words(across(width - 2 - string_width(head)) + "╮")}) |
                     frame,
                 hbox({separator() | frame, body, separator() | frame}) | flex,
                 words("╰" + across(width - 2) + "╯") | frame});
}

}  // namespace bt
