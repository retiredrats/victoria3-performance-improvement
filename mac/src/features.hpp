#pragma once
#include "runtime.hpp"
#include <vector>

// Each feature lists the symbols it needs and the entries it hooks. Hook::target points at the
// variable that receives the resolved address; main.cpp dereferences it after resolving.
namespace v3mac {
// CJominiSession::IsMultiplayer() of the global session (GameIsMultiplayer, 101ce62a0). Features
// that replace game code run the native code there until two machines have been checked together.
inline bool multiplayer() { return *at<const volatile std::int32_t*>(0x106e1fee8 + 0x3e8) != 0; }
}

namespace v3mac::ship_queue {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::pace {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
void start();
std::int64_t now();  // milliseconds
bool idle();         // nobody has touched the keyboard or mouse for a while
bool racing();       // the game runs at the highest speed, not paused and not just loaded
void sleep_until_tick_ends(std::int64_t rest);  // or for a short while, at most `rest` milliseconds
void simulation_idle();  // called by the simulation when it has nothing left to do; wakes the main thread
void picture_cost(std::int64_t milliseconds);
int frame_interval();  // milliseconds between two frames while idle
}

namespace v3mac::frame_pace {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::gui_pace {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::goods {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::prestige_cost {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::modifier_add {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::flag_strings {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::sol_modifiers {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::pop_strength {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::goods_pool {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::invest {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::invest_parallel {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::order_memo {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::legitimacy {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::migration_lookup {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::profession_cap {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::unit_number {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::pop_set {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::dead_pop {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::migration_sort {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::migration_scan {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::movement_predict {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::queue_index {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::isqrt_memo {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::queue_valid {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::db_access {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::ship_usage {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::yield {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void start();
void report();
}

namespace v3mac::route_memo {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::migration_table {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::balance {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::load_guard {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::army_power {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::naval {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::unit_count {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::unit_supply {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::unit_modifier {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::path_reach {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::market_interest {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::state_trades {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::substitution {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::token_write {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::save_zip {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::wake {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
void start();
}

namespace v3mac::portrait_test {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::gfx_census {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
void start();
}

namespace v3mac::heap_census {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
void start();
}

namespace v3mac::save_test {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::diag {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}

namespace v3mac::decisions {
void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks);
void report();
}
