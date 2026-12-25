#include "tui/list.hpp"

#include <algorithm>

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
            if (rows_.size() < total_) rest();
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
            if (std::ranges::all_of(rows_, [&](auto& row) { return marked_.contains(row.id); }))
                for (auto& row : rows_) marked_.erase(row.id);
            else
                for (auto& row : rows_) marked_.emplace(row.id, row);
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
    for (auto& [id, row] : marked_) out.push_back(row);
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

Element List::draw(bool active) {
    if (cursor_ < top_) top_ = cursor_;
    if (cursor_ >= top_ + height()) top_ = cursor_ - height() + 1;
    Elements lines;
    for (size_t i = top_; i < std::min(rows_.size(), top_ + height() + kMore); ++i) {
        const Row& row = rows_[i];
        const bool marked = marked_.contains(row.id);
        Element line =
            hbox({words(marked ? "● " : "  "), words(row.text) | flex, words("  " + row.note + " ") | dim});
        if (marked) line = line | color(Color::Yellow);
        if (i == cursor_) line = active ? line | inverted : line | bold;
        lines.push_back(line);
    }
    if (rows_.empty()) lines.push_back(words("  nothing here") | dim);
    std::string head = " " + title() + "  " + (rows_.empty() ? "0" : std::to_string(cursor_ + 1)) + "/" +
                       std::to_string(std::max(total_, rows_.size()));
    if (!marked_.empty()) head += "  ● " + std::to_string(marked_.size());
    if (!query_.empty()) head += "  /" + query_;
    Element body = vbox(std::move(lines)) | yframe | reflect(box_) | flex;
    const auto frame = active ? color(Color::Cyan) : color(Color::GrayDark);
    return window(words(head + " ") | (active ? bold : nothing), body | color(Color::Default)) | frame;
}

}  // namespace bt
