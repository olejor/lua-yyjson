# Vendored code

| | |
|---|---|
| Library | [yyjson](https://github.com/ibireme/yyjson) |
| Release | 0.13.0, 2026-09-08 |
| Commit | `6447536015f3d600f3d65323b10976103b337ca7` |
| Licence | MIT, [yyjson/LICENSE](yyjson/LICENSE) |
| Changes | none |

`SHA256SUMS` holds the sum of each file, and `make deps` checks them.

To update: replace the three files from a release, change this table, write the new sums with
`cd vendor && sha256sum yyjson/LICENSE yyjson/yyjson.c yyjson/yyjson.h > SHA256SUMS`, then run
`make check test asan fuzz`.
