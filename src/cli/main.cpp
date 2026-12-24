// The command line frontend. It only shows things and passes on what the user wants; all rules are in the
// engine.

#include "cli/common.hpp"

using namespace bt;

namespace {

struct ConnectOptions {
    std::string host, socket;
    bool local = false;
};

void connect(const ConnectOptions& o) {
    const int choices = !o.host.empty() + !o.socket.empty() + o.local;
    if (choices > 1) throw Error("invalid", "choose one of HOST, --socket and --local");
    json connection = choices ? json::object() : saved_connection();
    if (!o.host.empty()) connection["ssh"] = o.host;
    if (!o.socket.empty()) connection["socket"] = fs::absolute(o.socket).string();
    if (!data_option.empty()) connection["data"] = data_option;
    const Client client(connection);  // only a connection that works is saved
    if (choices) save_connection(connection);
    std::cout << "Connected to " << plain(connection.value("ssh", connection.value("socket", "this machine")))
              << ", bibterm-engine " << plain(client.about()["version"]) << "\n";
}

[[noreturn]] void watch() {
    json seen = engine().call("changes.wait", {{"timeout", 0}});
    for (;;) {
        for (auto& c : seen["changes"]) {
            const std::string name = plain(c.value("name", c["id"]));
            if (as_json)
                std::cout << text(c) << std::endl;
            else
                std::cout << plain(c["time"]) << "  " << plain(c["device"]) << "  " << plain(c["kind"]) << " "
                          << name << (c.contains("name") ? "" : " removed") << std::endl;
        }
        seen = engine().call("changes.wait", {{"after", seen["last"]}, {"timeout", 3600}});
    }
}

void print_error(const Error& e) {
    std::cerr << "bibterm: " << e.what() << "\n";
    if (e.code == "conflict" && e.data.is_array())
        for (auto& c : e.data)
            std::cerr << "  " << plain(c["path"]) << "\n    now:   " << plain(c["current"])
                      << "\n    yours: " << plain(c["yours"]) << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    CLI::App app{"bibterm: a bibliography and file manager", "bibterm"};
    app.fallthrough();  // --json and --data may also come after the command
    app.set_version_flag("--version", BIBTERM_VERSION);
    app.require_subcommand(1);
    app.add_option("--data", data_option, "Data folder on the engine's machine");
    app.add_flag("--json", as_json, "Print JSON, for scripts");

    ConnectOptions connecting;
    auto* c =
        app.add_subcommand("connect", "Choose the engine to use; without arguments, test the connection");
    c->add_option("host", connecting.host, "Another machine, as in: ssh HOST");
    c->add_option("--socket", connecting.socket, "A Unix socket, such as one forwarded with ssh -L");
    c->add_flag("--local", connecting.local, "This machine");
    c->callback([&] { connect(connecting); });

    add_item_commands(app);
    add_file_commands(app);
    add_record_commands(app);

    bool repair = false;
    int exit_code = 0;
    c = app.add_subcommand("check", "Look for damaged or missing data");
    c->add_flag("--repair", repair, "Repair what can be repaired from the second copy");
    c->callback([&] {
        const json result = engine().call("check", {{"repair", repair}});
        for (auto& p : result["problems"]) exit_code |= !p["repaired"].get<bool>();
        if (!readable(result)) return;
        for (auto& p : result["problems"])
            std::cout << (p["repaired"] ? "repaired: " : "problem: ") << plain(p["problem"]) << "\n";
        if (!result.contains("items")) return;
        std::cout << "Checked " << result["items"] << " items and " << result["files"] << " files: "
                  << (result["problems"].empty() ? "all good"
                                                 : std::to_string(result["problems"].size()) + " problems")
                  << "\n";
    });
    app.add_subcommand("watch", "Show what any client changes, as it happens")->callback(watch);
    app.add_subcommand("reindex", "Rebuild the search index")->callback([&] { engine().call("reindex"); });

    // A word such as -tag:read belongs to the query. The space keeps it from being taken for an option.
    Strings arguments;
    for (int i = argc - 1; i > 0; --i) {
        const std::string argument = argv[i];
        const bool negated = argument.size() > 2 && argument[0] == '-' && argument[1] != '-';
        arguments.push_back((negated ? " " : "") + argument);
    }
    try {
        app.parse(arguments);
        remind_of_changes();
        return exit_code;
    } catch (const CLI::ParseError& e) {
        return app.exit(e);
    } catch (const Error& e) {
        print_error(e);
    } catch (const std::exception& e) {
        std::cerr << "bibterm: " << e.what() << "\n";
    }
    return 1;
}
