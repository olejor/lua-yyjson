# From the versions before 1.0

The module is still loaded with `require("yyjson")`.

`encode`, `decode`, `new`, `array`, `new_array`, `null`, the context's `encode` and `decode`, and the four flags
`READ_NOFLAG`, `READ_ALLOW_COMMENTS`, `WRITE_NOFLAG` and `WRITE_PRETTY` are called as before. A failure is still `nil` and
a message. These results are different:

| Call | Before | 1.0 |
|---|---|---|
| `decode("1700000000000")` | `-807049216`, cut to 32 bits | `1700000000000` |
| `decode('{"a":null}')` without a global `yyjson` | an error | works |
| `decode` of more than 256 KB | refused | works up to `max_size`, 16 MiB |
| `encode({ 1, 2, 3 })`, not marked as an array | `{}` | `[1,2,3]` |
| `encode({ "a", b = 1 })` | `{"b":1}`, the list part lost | `{"1":"a","b":1}` |
| `encode` of a function, a thread or another userdata inside a table | left out | `nil` and a message |
| `encode` of a key with a NUL byte | cut at the NUL | written whole |
| `encode` of a table that contains itself | a Lua stack overflow error | `nil` and a message |
| an array or object nested deeper than 1000 levels | accepted | `nil` and a message, see `max_depth` |
| `encode` of `ngx.null` or `cjson.null` inside a table | left out | `null` |
| text over 16 MiB from `encode` | written | `nil` and a message, see `max_size` |
| an unknown flag, or one that is not a number | ignored or passed on | raises an error |
| `decode` errors | `Failed to parse JSON` | line, column and reason, and the byte as a third value |
