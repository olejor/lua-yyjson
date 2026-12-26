# lua-yyjson

A Lua binding for yyjson: one C file, `src/lua_yyjson.c`. How to use it is in `README.md`, why it is built this way in
`docs/DESIGN.md`.

## Build and gates

`make`, `make check`, `make test`, `make asan`, `make fuzz`. Run `check`, `test` and `asan` before a commit, on LuaJIT and
on one of Lua 5.1 to 5.4, and `fuzz` when `decode` or `encode` changes.

## Conventions

| | |
|---|---|
| Language | C11 with GNU extensions, on Linux; the Lua 5.1 C API plus what `LUA_VERSION_NUM` allows |
| Warnings | `-Wall -Wextra`; `make warncheck` adds `-Werror` |
| Dependencies | Lua and libc; yyjson in `vendor/`, never edited |
| Format | `.clang-format`, clang-format 18, `make fmtcheck`; `.editorconfig` for the rest |
| Comments | why, not what; one line, three at most |
| Memory | every allocation is reachable from `work` before the next Lua call that can raise |
| Version | `VERSION` and `CHANGELOG.md`; `make lint` compares them |
| Commits | `type: did something`, the subject line only |
