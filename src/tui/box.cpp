#include "tui/box.hpp"

#include <algorithm>
#include <ftxui/component/component.hpp>
#include <ftxui/screen/string.hpp>
#include <sstream>

#include "core/fold.hpp"
#include "tui/list.hpp"

namespace bt {

using namespace ftxui;

// ---------- Finding ----------

static std::vector<std::string> words_of(const std::string& text) {
    std::istringstream in(sort_key(text));
    std::vector<std::string> out;
    for (std::string word; in >> word;) out.push_back(word);
    return out;
}

// "cib" fits "cited by": each letter follows the one before or begins a word.
static bool jumps(const std::string& letters, size_t i, const std::string& name, size_t next, bool first) {
    if (i == letters.size()) return true;
    for (size_t j = next; j < name.size(); ++j) {
        const bool begins = j == 0 || name[j - 1] == ' ';
        if (name[j] == letters[i] && (begins || (!first && j == next)) &&
            jumps(letters, i + 1, name, j + 1, false))
            return true;
    }
    return false;
}

double fitness(const Choice& choice, const std::string& typed) {
    const auto name = words_of(choice.name), also = words_of(choice.also), help = words_of(choice.help);
    const std::string whole = sort_key(choice.name);
    double total = 0;
    for (auto& wanted : words_of(typed)) {
        double best = 0;
        auto consider = [&](const std::vector<std::string>& words, double same, double begins) {
            for (size_t i = 0; i < words.size(); ++i)
                if (words[i].starts_with(wanted))
                    best = std::max(best,
                                    (words[i] == wanted ? same : begins) + 1.0 / static_cast<double>(i + 1));
        };
        consider(name, 10, 8);
        consider(also, 9, 5);
        consider(help, 1, 1);
        if (best < 4 && jumps(wanted, 0, whole, 0, true)) best = 4;
        if (best == 0) return 0;
        total += best;
    }
    // Of two that fit equally well, the shorter name is meant.
    return total + 1.0 / static_cast<double>(whole.size() + 2);
}

std::vector<Choice> best(std::vector<Choice> choices, const std::string& typed) {
    std::vector<std::pair<double, Choice>> found;
    for (auto& choice : choices) {
        const double value = words_of(typed).empty() ? 1 : fitness(choice, typed);
        if (value > 0) found.emplace_back(value - (choice.why_not.empty() ? 0 : 1000), std::move(choice));
    }
    std::ranges::stable_sort(found, [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<Choice> out;
    for (auto& [value, choice] : found) out.push_back(std::move(choice));
    return out;
}

std::string expanded(const std::string& path) {
    const char* home = std::getenv("HOME");
    return (path.starts_with("~/") || path == "~") && home ? home + path.substr(1) : path;
}

std::vector<Choice> paths(const std::string& typed) {
    const size_t slash = typed.rfind('/');
    const std::string folder = slash == typed.npos ? "" : typed.substr(0, slash + 1),
                      start = lower(typed.substr(folder.size()));
    if (typed.empty()) return {};
    std::vector<Choice> out;
    std::error_code error;
    int looked = 0;
    for (fs::directory_iterator it(folder.empty() ? "." : expanded(folder), error), end;
         !error && it != end && ++looked < 5000; it.increment(error)) {
        const std::string name = it->path().filename();
        if (!lower(name).starts_with(start) || (name[0] == '.' && !start.starts_with('.'))) continue;
        std::error_code ignored;
        const std::string shown = name + (it->is_directory(ignored) ? "/" : "");
        out.push_back({.name = shown, .text = folder + shown});
    }
    std::ranges::sort(out, {},
                      [](const Choice& c) { return std::pair(!c.name.ends_with('/'), sort_key(c.name)); });
    return out;
}

// ---------- The box ----------

Box::Box(Options options) : options_(std::move(options)), typed_(options_.text) {
    InputOption input;
    input.multiline = false;
    input.cursor_position = &place_;
    input.transform = [](InputState state) { return state.element; };
    input_ = Input(&typed_, input);
    place_ = static_cast<int>(typed_.size());
    changed();
}

void Box::changed() {
    before_ = typed_;
    message_.clear();
    choices_ = options_.choices ? options_.choices(typed_) : std::vector<Choice>();
    cursor_ = options_.take_first && !choices_.empty() ? 0 : -1;
}

void Box::set(const std::string& text) {
    typed_ = text;
    place_ = static_cast<int>(text.size());
    changed();
}

// From the last one it goes on to the first one.
void Box::move(int lines) {
    const int count = static_cast<int>(choices_.size());
    if (count == 0) return;
    message_.clear();
    if (std::abs(lines) > 1)
        cursor_ = std::clamp(cursor_ + lines, 0, count - 1);
    else
        cursor_ = cursor_ < 0 && lines < 0 ? count - 1 : (cursor_ + lines + count) % count;
}

std::optional<Done> Box::take(const Choice& choice) {
    if (!choice.why_not.empty()) {
        message_ = choice.name + ": " + choice.why_not;
        return std::nullopt;
    }
    if (choice.run) return choice.run;
    const std::string text = choice.text;
    set(text);
    if (text.ends_with('/')) return std::nullopt;  // a folder: go on inside
    return [enter = options_.enter, text] { enter(text); };
}

std::optional<Done> Box::event(const Event& event) {
    const Choice* here = cursor_ >= 0 ? &choices_[static_cast<size_t>(cursor_)] : nullptr;
    if (event == Event::Escape || event == Event::CtrlC) return options_.cancel ? options_.cancel : [] {};
    if (event == Event::ArrowDown || event == Event::CtrlN || event == Event::CtrlP) {
        move(1);
    } else if (event == Event::ArrowUp) {
        move(-1);
    } else if (event == Event::PageDown || event == Event::PageUp) {
        move(event == Event::PageDown ? page_ : -page_);
    } else if (event == Event::Tab) {
        // The only possibility, the one under the cursor, or as far as all have in common.
        std::vector<std::string> texts;
        for (auto& choice : choices_)
            if (!choice.run) texts.push_back(choice.text);
        if (here && !here->run) {
            set(std::string(here->text));
        } else if (texts.empty()) {
            move(1);
        } else {
            std::string common = texts[0];
            for (auto& text : texts)
                while (!lower(text).starts_with(lower(common))) common.pop_back();
            while (!common.empty() && (common.size() < texts[0].size()) &&
                   (texts[0][common.size()] & 0xC0) == 0x80)
                common.pop_back();
            if (common.size() > typed_.size())
                set(common);
            else
                move(1);
        }
    } else if (event == Event::Return) {
        if (here) return take(Choice(*here));
        if (options_.take_first) return std::nullopt;
        return [enter = options_.enter, text = typed_] { enter(text); };
    } else {
        input_->OnEvent(event);
        if (typed_ != before_) {
            changed();
            if (options_.typing) options_.typing(typed_);
        }
    }
    return std::nullopt;
}

Element Box::draw(int width, int height) {
    if (at_the_bottom()) return hbox({words(options_.label) | bold, input_->Render() | flex});
    const int inside = std::min(width - 4, 110) - 4;
    page_ = std::max(std::min(height * 3 / 5, 18), 3);
    int names = 0;
    for (auto& choice : choices_) names = std::max(names, string_width(choice.name));
    names = std::min(names, options_.take_first ? inside * 2 / 5 : inside);
    const int count = static_cast<int>(choices_.size()),
              top = std::clamp(cursor_ - page_ + 1, 0, std::max(count - page_, 0));
    Elements lines{hbox({words("> ") | bold | color(Color::Cyan), input_->Render() | flex})};
    if (count > 0) lines.push_back(separatorLight());
    for (int i = top; i < std::min(count, top + page_); ++i) {
        const Choice& c = choices_[static_cast<size_t>(i)];
        const bool possible = c.why_not.empty(), here = i == cursor_;
        const int keys = string_width(c.keys), rest = std::max(inside - names - keys - 4, 0);
        Element name = words(fitted(c.name, names)) | size(WIDTH, EQUAL, names + 2);
        Element line = hbox({possible ? name | bold : name,
                             words(fitted(possible ? c.help : c.why_not, rest)) | dim | flex,
                             here ? words(c.keys) : words(c.keys) | color(Color::Cyan)});
        if (!possible) line = line | dim;
        lines.push_back(here ? line | inverted : line);
    }
    if (count > page_) lines.push_back(words(std::to_string(count - page_) + " more") | dim);
    if (!message_.empty()) lines.push_back(words(fitted(message_, inside)) | color(Color::Yellow));
    Element content = window(words(" " + options_.label + " ") | bold,
                             hbox({words(" "), vbox(std::move(lines)) | flex, words(" ")}));
    return vbox({words(""),
                 hbox({filler(), content | clear_under | size(WIDTH, EQUAL, inside + 4), filler()}),
                 filler()});
}

}  // namespace bt
