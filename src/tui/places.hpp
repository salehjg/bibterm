#pragma once
// The lists of the program, each with what is special about it.

#include "client/citations.hpp"
#include "tui/app.hpp"

namespace bt {

// Libraries, their collections, and saved searches. The list of items follows the cursor.
class Collections : public List {
  public:
    using List::List;
    std::string title() const override { return "Collections"; }
    std::vector<Action> actions() const override;
    void load() override;
    bool act(Action action) override;
    void moved() override;

  private:
    std::vector<Row> all_;
};

class Items : public List {
  public:
    using List::List;
    std::string title() const override { return app_.place().name + ", " + order_text(); }
    std::vector<Action> actions() const override;
    void load() override;
    void more() override;
    void rest() override;
    bool act(Action action) override;
    ftxui::Elements details() const override;
    std::vector<Order> orders() const override;
    void restart();  // for another place

  private:
    json wanted() const;
    void fetch(size_t from, size_t count, bool to_the_end = false);
    void add(const std::string& source);
    void edit(const json& item);
    void remove();
    void tag(const std::string& tags);
};

// The files and notes of an item.
class Files : public List {
  public:
    Files(App& app, const json& item) : List(app), item_(item) {}
    std::string title() const override {
        return "Files of " + item_["citekey"].get<std::string>() + ", " + order_text();
    }
    std::vector<Order> orders() const override;
    std::vector<Action> actions() const override;
    void load() override;
    bool act(Action action) override;
    ftxui::Elements details() const override;

  private:
    json item_;
};

// Works that cite an item, or that it cites. Those that the present collection has already are left out.
class Works : public List {
  public:
    Works(App& app, const json& item, const std::string& direction);
    std::string title() const override;
    std::vector<Action> actions() const override;
    void load() override;
    void more() override;
    bool act(Action action) override;
    std::vector<Order> orders() const override;
    bool search_while_typing() const override { return false; }  // each search counts at OpenAlex
    ftxui::Elements details() const override;

  private:
    void add();

    json item_;
    std::string direction_;
    Place place_;  // where works are added
    bool loading_ = false;
    size_t left_out_ = 0;
    bool partial_ = false;              // not all of them could be sorted
    std::shared_ptr<Citations> pages_;  // while loading, only the job uses it
};

// Where to put some items.
class Chooser : public List {
  public:
    Chooser(App& app, std::vector<Row> items) : List(app), items_(std::move(items)) {}
    std::string title() const override {
        return "Put " + std::to_string(items_.size()) + (items_.size() == 1 ? " item" : " items") + " into";
    }
    std::vector<Action> actions() const override;
    void load() override;
    bool act(Action action) override;

  private:
    std::vector<Row> items_, all_;
};

// What an item could be.
class Suggestions : public List {
  public:
    Suggestions(App& app, const json& item) : List(app), item_(item) {}
    std::string title() const override { return "What is " + item_["citekey"].get<std::string>(); }
    std::vector<Action> actions() const override;
    void load() override;
    bool act(Action action) override;

  private:
    void show_found();
    void accept(const std::string& id);

    json item_;
};

// The ways to sort another list.
class Orders : public List {
  public:
    Orders(App& app, std::shared_ptr<List> target) : List(app), target_(std::move(target)) {}
    std::string title() const override { return "Sort by; the same again reverses"; }
    std::vector<Action> actions() const override { return {Action::into, Action::back}; }
    void load() override;
    bool act(Action action) override;

  private:
    std::shared_ptr<List> target_;
};

class Help : public List {
  public:
    using List::List;
    std::string title() const override { return "Keys, the same in every list"; }
    std::vector<Action> actions() const override { return {}; }
    void load() override;
};

// A job that edits each of these items, and says so at the end.
void edit_each(App& app, const std::vector<Row>& items, const json& changes, const std::string& done);
void open_file(App& app, const std::string& item, const std::string& file);
void write_note(App& app, const std::string& item, const std::string& file);

}  // namespace bt
