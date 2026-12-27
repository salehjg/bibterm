#pragma once
// What all lists have in common: moving, marking, searching and drawing. A place in the program is such a
// list and adds only what is special about it.

#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/box.hpp>
#include <map>
#include <memory>
#include <optional>
#include "client/display.hpp"
#include "tui/box.hpp"
#include "tui/keys.hpp"

namespace bt {

// One line on the screen. (bt::text turns JSON into a string.)
inline ftxui::Element words(const std::string& s) { return ftxui::text(s); }

// The beginning of a text that fits, and … if it was longer.
std::string fitted(const std::string& s, int width);

class App;
// A way to sort a list. `usual` and `reversed` say in words what the two directions mean.
struct Order {
    std::string id, label, usual, reversed;
    bool descending = false;  // as usual
};

struct Row {
    std::string id, text;
    std::string note = "";                        // on the right
    json data = nullptr;                          // what the row stands for
    std::optional<Headline> head = std::nullopt;  // for an item or a work, which is drawn in columns
};

class List : public std::enable_shared_from_this<List> {
  public:
    explicit List(App& app) : app_(app) {}
    virtual ~List() = default;

    virtual std::string title() const = 0;
    virtual std::vector<Action> actions() const = 0;  // what is special here, for the line at the bottom
    virtual void load() = 0;                          // the rows for query_; also after a change elsewhere
    virtual void more() {}                            // the next rows, if they come in parts
    // Loads all of them, and then does this. False if they cannot be loaded at once.
    virtual bool rest(Done) { return false; }
    virtual bool act(Action) { return false; }  // after why_not has found nothing
    // Why something cannot be done here and now. Empty if it can.
    virtual std::string why_not(Action) const { return "not in this list"; }
    virtual void moved() {}  // to another row
    virtual bool search_while_typing() const { return true; }
    virtual ftxui::Elements details() const { return {}; }

    bool handle(Action action);
    virtual std::vector<Order> orders() const { return {}; }  // the first one is used at the start
    void search(const std::string& query);
    void sort_by(const std::string& order);  // the same one again: the other direction
    std::string order_text() const;          // "by year, newest first"
    bool is_order(const std::string& id) const { return order().id == id; }
    const std::string& query() const { return query_; }
    const std::vector<Row>& rows() const { return rows_; }
    const Row* current() const { return cursor_ < rows_.size() ? &rows_[cursor_] : nullptr; }
    std::vector<Row> chosen() const;  // the marked rows, in this order, or else the current one
    size_t marked() const { return marked_.size(); }
    ftxui::Element draw(bool active, int width);
    int details_from = 0;  // how far the details are scrolled

  protected:
    void show(std::vector<Row> rows, size_t total);   // the cursor stays on its row
    void show_matching(const std::vector<Row>& all);  // for lists that are searched here
    void unmark_all() { marked_.clear(); }
    void move_to(size_t row);
    Order order() const;
    std::string sort_key() const { return (order().descending != reversed_ ? "-" : "") + order().id; }

    App& app_;
    std::vector<Row> rows_;
    std::string query_;
    size_t total_ = 0;

  private:
    void mark_all();  // or none, if all are marked
    size_t height() const { return static_cast<size_t>(std::max(box_.y_max - box_.y_min + 1, 1)); }

    size_t cursor_ = 0, top_ = 0;
    std::string order_;  // empty: the first one
    bool reversed_ = false;
    std::map<std::string, Row> marked_;  // also those that a search hides
    ftxui::Box box_;
};

}  // namespace bt
