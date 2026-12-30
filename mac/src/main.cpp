#include "features.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <string>
#include <unistd.h>

namespace v3mac {

// arm64 slice of Steam 1.15.3 (build 27028128)
const std::uint8_t kGameUuid[16] = {0x4C, 0xCF, 0x8C, 0xCB, 0x47, 0x65, 0x33, 0x0C,
                                    0xA3, 0x04, 0x46, 0x36, 0x88, 0x8A, 0x65, 0x58};
namespace {

struct Feature {
    const char* name;
    void (*collect)(std::vector<Symbol>&, std::vector<Hook>&);
    void (*report)();
    void (*start)() = nullptr;     // called once the hooks are in place
    const char* opt_in = nullptr;  // for tests: on if this variable is set, whatever V3PERF_OFF says
    bool on = false;
    const char* experiment = nullptr;  // opt in with 1, still respects V3PERF_OFF
};
Feature features[] = {
    // Register inside invest_parallel and route_memo, so the native verdict is visible in shadow mode.
    {.name = "decisions", .collect = decisions::collect, .report = decisions::report, .experiment = "V3PERF_DECISIONS"},
    {"ship_queue", ship_queue::collect, ship_queue::report},
    {.name = "isqrt_memo", .collect = isqrt_memo::collect, .report = isqrt_memo::report, .experiment = "V3PERF_ISQRT_MEMO"},
    {"goods", goods::collect, goods::report},
    {"prestige_cost", prestige_cost::collect, prestige_cost::report},
    {"sol_modifiers", sol_modifiers::collect, sol_modifiers::report},
    {"pop_strength", pop_strength::collect, pop_strength::report},
    {"goods_pool", goods_pool::collect, goods_pool::report},
    {"invest", invest::collect, invest::report},
    {"invest_parallel", invest_parallel::collect, invest_parallel::report},
    {"order_memo", order_memo::collect, order_memo::report},
    {"legitimacy", legitimacy::collect, legitimacy::report},
    {"migration_lookup", migration_lookup::collect, migration_lookup::report},
    {"profession_cap", profession_cap::collect, profession_cap::report},
    {"unit_number", unit_number::collect, unit_number::report},
    {"pop_set", pop_set::collect, pop_set::report},
    {"dead_pop", dead_pop::collect, dead_pop::report},
    {"migration_sort", migration_sort::collect, migration_sort::report},
    {"migration_table", migration_table::collect, migration_table::report},  // migration_scan hooks the same function and must run first
    {"migration_scan", migration_scan::collect, migration_scan::report},
    {"movement_predict", movement_predict::collect, movement_predict::report},
    {"queue_valid", queue_valid::collect, queue_valid::report},
    {"db_access", db_access::collect, db_access::report},
    {"ship_usage", ship_usage::collect, ship_usage::report},
    {"path_reach", path_reach::collect, path_reach::report},
    {"route_memo", route_memo::collect, route_memo::report},
    {"unit_supply", unit_supply::collect, unit_supply::report},
    {"unit_modifier", unit_modifier::collect, unit_modifier::report},
    {"modifier_add", modifier_add::collect, modifier_add::report},
    {"flag_strings", flag_strings::collect, flag_strings::report},
    {"naval", naval::collect, naval::report},
    {"army_power", army_power::collect, army_power::report},
    {"unit_count", unit_count::collect, unit_count::report},
    {.name = "market_interest", .collect = market_interest::collect, .report = market_interest::report, .experiment = "V3PERF_MODERN"},
    {"state_trades", state_trades::collect, state_trades::report},
    {"substitution", substitution::collect, substitution::report},
    {"token_write", token_write::collect, token_write::report},
    {"save_zip", save_zip::collect, save_zip::report},
    {"balance", balance::collect, balance::report},
    {"load_guard", load_guard::collect, load_guard::report},
    {"pace", pace::collect, pace::report, pace::start},
    {"frame_pace", frame_pace::collect, frame_pace::report},  // these two need pace for its idle()
    {"gui_pace", gui_pace::collect, gui_pace::report},
    {"yield", yield::collect, yield::report, yield::start},
    {"wake", wake::collect, wake::report, wake::start},
    {"portrait_test", portrait_test::collect, portrait_test::report, nullptr, "V3PERF_TEST_PORTRAIT"},
    {"save_test", save_test::collect, save_test::report, nullptr, "V3PERF_TEST_SAVE"},
    {"gfx_census", gfx_census::collect, gfx_census::report, gfx_census::start, "V3PERF_GFX_MEMORY"},
    {"heap_census", heap_census::collect, heap_census::report, heap_census::start, "V3PERF_HEAP"},
    {"diag", diag::collect, diag::report, nullptr, "V3PERF_DIAG"},
};

void* reporter(void*) {
    pthread_setname_np("v3perf-report");
    for (;;) {
        sleep(10);
        for (const auto& f : features)
            if (f.on && (counters || f.opt_in)) f.report();
    }
}

__attribute__((constructor)) void start() {
    char path[4096];
    std::uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size)) return;
    const char* name = std::strrchr(path, '/');
    if (std::strcmp(name ? name + 1 : path, "victoria3")) return;  // inherited by a child process
    if (!uuid_matches()) return log("inactive reason=game_build_mismatch");
    std::vector<Symbol> symbols;
    std::vector<Hook> hooks;
    std::string names;
    decide_counting();  // before the loop below edits the environment
    const char* every = std::getenv("V3PERF_SHADOW");
    const std::string shadow = every ? every : "";
    const char* cwe = std::getenv("V3PERF_CWE_SAFE");
    const bool cold_war = cwe && !std::strcmp(cwe, "1");
    for (auto& f : features) {
        if (cold_war && !std::strcmp(f.name, "invest_parallel")) continue;
        if (f.experiment) {
            const char* flag = std::getenv(f.experiment);
            if (!flag || std::strcmp(flag, "1")) continue;
        }
        if (!(f.on = f.opt_in ? std::getenv(f.opt_in) != nullptr : !listed("V3PERF_OFF", f.name, false))) continue;
        const bool checks = !shadow.empty() && listed("V3PERF_SHADOW_ONLY", f.name, true);
        if (checks) setenv("V3PERF_SHADOW", shadow.c_str(), 1);
        else unsetenv("V3PERF_SHADOW");
        f.collect(symbols, hooks);
        names += names.empty() ? "" : ",";
        names += f.name;
    }
    if (names.empty()) return log("inactive reason=all_features_off");
    if (!resolve(symbols)) return log("inactive reason=missing_symbols");
    for (auto& h : hooks) h.target = *static_cast<void**>(h.target);
    if (!install(hooks.data(), hooks.size())) return log("inactive reason=hook_failed");
    log("active features=%s hooks=%zu", names.c_str(), hooks.size());
    for (const auto& f : features)
        if (f.on && f.start) f.start();
    if (!counters && std::none_of(std::begin(features), std::end(features), [](const Feature& f) { return f.on && f.opt_in; })) return;
    pthread_t thread;
    if (!pthread_create(&thread, nullptr, reporter, nullptr)) pthread_detach(thread);
}

} // namespace
} // namespace v3mac
