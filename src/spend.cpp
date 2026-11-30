#include "cli.hpp"
#include "fsutil.hpp"
#include <chrono>
#include <format>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>

namespace zaicli {
void show_spend(const std::filesystem::path& state, const std::string& period) {
    using namespace std::chrono;
    using nlohmann::json;
    auto now = floor<seconds>(system_clock::now());
    std::string cutoff;
    if (period == "today")
        cutoff = std::format("{:%F}", floor<days>(now));
    else if (period == "7d" || period == "30d")
        cutoff = std::format("{:%FT%TZ}", now - days(period == "7d" ? 7 : 30));
    else if (period != "all")
        throw Error{Exit::usage, "--since accepts today, 7d, 30d or all"};
    const auto file = state / "costs.jsonl";
    std::map<std::string, std::pair<std::string, std::optional<double>>> calls;
    bool partial = false;
    if (checked(file_present(file))) {
        auto lock = checked(lock_state_file(state, "costs.lock"));
        std::istringstream data(checked(read_private_file(file)));
        std::size_t line_no = 0;
        for (std::string line; std::getline(data, line);) {
            ++line_no;
            auto record = json::parse(line, nullptr, false);
            if (record.is_discarded()) {
                std::cerr << std::format("Ignoring unreadable ledger line {}.\n", line_no);
                partial = true;
                continue;
            }
            auto corrupt = [&] {
                throw Error{Exit::config, std::format("invalid ledger record at line {}", line_no)};
            };
            if (!record.is_object() || !record.contains("call_id") ||
                !record["call_id"].is_string() || !record.contains("type") ||
                !record["type"].is_string())
                corrupt();
            auto id = record["call_id"].get<std::string>();
            if (record["type"] == "pending") {
                if (calls.contains(id) || !record["time"].is_string() ||
                    !record["model"].is_string())
                    corrupt();
                if (record["time"].get<std::string>() >= cutoff)
                    calls[id] = {record["model"].get<std::string>(), {}};
            } else if (record["type"] == "result") {
                if (!record.contains("estimated_usd"))
                    corrupt();
                const auto& cost = record.at("estimated_usd");
                if (!cost.is_null() && (!cost.is_number() || cost.get<double>() < 0))
                    corrupt();
                if (calls.contains(id) && cost.is_number())
                    calls[id].second = cost.get<double>();
            } else
                corrupt();
        }
    }
    double total = 0;
    std::size_t unknown = 0;
    std::map<std::string, double> by_model;
    for (const auto& [id, call] : calls) {
        if (call.second) {
            total += *call.second;
            by_model[call.first] += *call.second;
        } else
            ++unknown;
    }
    for (const auto& [model, cost] : by_model)
        std::cout << std::format("{}  ${:.6f}\n", model, cost);
    std::cout << std::format("Known estimated total: ${:.6f}\nCalls: {} (unknown cost: {})\n",
                             total, calls.size(), unknown);
    if (partial)
        throw Error{Exit::config,
                    "spending totals are partial; the ledger contains unreadable records"};
}
} // namespace zaicli
