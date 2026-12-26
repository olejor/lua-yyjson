# Design

| Decision | Reason |
|---|---|
| yyjson is compiled in, with hidden symbols | the module works without a system package, and another copy of yyjson in the process is not mixed with this one |
| decode walks the document in a loop with its own stack | yyjson and Lua values nest as deep as the input says; the C stack does not grow with it |
| work memory lives in a userdata with a finalizer | Lua raises errors with `longjmp`, so a local pointer would leak; the collector frees it |
| one such userdata is kept for the next call | a call costs no userdata; a call from a finalizer inside another call finds the slot empty and makes its own |
| encode points into the Lua strings | the value on the stack keeps them alive, and nothing between the first string and the finished text allocates Lua memory, so the collector does not run |
| encode keeps a running count that never exceeds the length of the text | a table reached by 2^40 paths, or deep indentation, is refused before it uses memory |
| `null` is one userdata for each Lua state, kept in the registry and as an upvalue | programs read fields of it and print it, which light userdata does not allow; no global name can change it |
| a table is a list only when its keys are exactly 1 to n | other rules lose keys or write `null` for keys that were never set |
| messages never hold keys or values | they are often logged |

The check for a list reads every key of an unmarked table, O(n). Encoding reads every key anyway, so the order is the same;
`make bench` has the row *unmarked list of 10,000*. A table marked with `array`, or decoded from an array, skips it.

## Input points

| Entry | Sent by | Limit | Harness |
|---|---|---|---|
| `decode` | anyone whose JSON the program reads | `max_size`, `max_depth` | `tests/fuzz/decode.c` |
| `encode` | the program, with values that may come from outside | `max_size`, `max_depth` | `tests/fuzz/encode.c` |
| `new` options, flags | the program | checked, an unknown one raises | `tests/test.lua` |

## Tests

| Target | What it shows |
|---|---|
| `make unit` | behaviour, on any supported Lua |
| `make alloc` | each allocation fails in turn, in the module, yyjson and Lua; every run ends with a value or an error and leaves nothing allocated |
| `make replay` | the fuzz corpus, without clang |
| `make asan` | the unit tests and the corpus under the address and undefined-behaviour sanitizers |
| `make fuzz` | decoded text encodes and decodes to the same value; accepted values are within the limits |
