#pragma once
// Two-strike moves whose second strike cannot be blocked once the first has hit (secondhits.cpp).
struct X86Context;

namespace mkda::secondhits {

// from the hit test (sub_000547B0), before it runs: a listed second strike's reach
void BeforeHitTest(X86Context& ctx);

}  // namespace mkda::secondhits
