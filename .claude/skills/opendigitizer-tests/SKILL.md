---
name: opendigitizer-tests
description: load this when writing or reviewing tests in opendigitizer, including UI tests
---

When writing tests that need a dashboard, try to use `TestDashboardRunner.hpp` when implementing the global test state.
Factor out common test utilities into this header to reduce duplication between tests. For short (<=15 line)
dashboards, you may define them inline with strings, but generally prefer creating `qa_foo.grc` files in
`src/ui/test/examples/` and using the `TestDashboardRunner::reload()` function.

## waiting for conditions

No `sleep` or timing-dependent tests — use deterministic scheduling or event signalling. This includes
"belt-and-suspenders" waits and sleeps. If you think the test should pass without the sleep, then the sleep should not
be there at all. An example would be `ctx->Yield(10);` in a UI test. This is unacceptable. In this case, one of these is
applicable, in order of likelihood:

a) the test should pass without the sleep/wait, remove it, and investigate any breakage

b) the condition of completion is verifiable but the time it takes to complete is nondeterministic or not part of any
API contract, in which case you should use `waitUntil()` or similar. ctest handles failing a timed-out test. If a UI
component in the project has an animation or something that takes multiple frames, the component should provide a
function like `namespace detail { bool isFooComponentAnimating(); }` so tests can use `waitUntil()` on it.

c) (rarest) This is correct, iff the task cannot easily be verified as completed and the amount of computation is
deterministic. the only known example of this is the node editor which may take 2 frames to resolve the positions of
nodes, hence some `ctx->Yield(2)` in some tests. The only time it really makes sense to do is when dealing with
third-party code, otherwise a function to observe the state of progress can be added, as in item b) of this list

## variants

A UI test runs once; both `DIGITIZER_DARK_MODE` values come from the CI environment, not duplicated test code. A touch
variant only where the gesture differs from the mouse; a capture only for a new visual.
