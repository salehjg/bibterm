#pragma once
// Lists about the program itself: settings, and everything that concerns the library as a whole.

#include "tui/app.hpp"

namespace bt {

class Settings : public List {
  public:
    using List::List;
    std::string title() const override { return "Settings"; }
    std::vector<Action> actions() const override { return {Action::into, Action::remove, Action::back}; }
    void load() override;
    bool act(Action action) override;
    std::string why_not(Action action) const override;
    ftxui::Elements details() const override;

  private:
    void set(const json& setting, const json& value);
};

// Lines with a name and a value, or something to do.
class Page : public List {
  public:
    using Lines = std::vector<Choice>;
    Page(App& app, std::string title, std::function<Lines(Client&)> lines)
        : List(app), title_(std::move(title)), lines_(std::move(lines)) {}
    std::string title() const override { return title_; }
    std::vector<Action> actions() const override { return {Action::into, Action::back}; }
    void load() override;
    bool act(Action action) override;
    std::string why_not(Action action) const override;
    ftxui::Elements details() const override;

  private:
    std::string title_;
    bool first_ = true;
    std::function<Lines(Client&)> lines_;
    std::map<std::string, Done> runs_;
};

std::shared_ptr<List> data_page(App& app);  // the data folder, backups, and what can be done with them

}  // namespace bt
