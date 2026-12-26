-- SPDX-License-Identifier: MIT
-- Speed against lua-cjson. Usage: bench.lua [seconds per row]; rows without cjson when it is absent.
local yyjson = require("yyjson")
local has_cjson, cjson = pcall(require, "cjson")
-- lua-cjson refuses the null of yyjson, and yyjson takes both.
local null = has_cjson and cjson.null or yyjson.null
local seconds = tonumber(arg and arg[1]) or 0.3
local ROUNDS = 15

if has_cjson then
    cjson.encode_max_depth(1000)
end

local function records(n)
    local list = yyjson.new_array(n)
    for i = 1, n do
        list[i] = {
            id = i,
            name = "user number " .. i,
            email = "user" .. i .. "@example.com",
            active = i % 2 == 0,
            score = i * 1.37,
            created = 1700000000000 + i,
            tags = yyjson.array({ "alpha", "beta", "gamma" }),
            address = { city = "Example", zip = "0" .. i, note = null },
        }
    end
    return list
end

local function numbers(n)
    local list = yyjson.new_array(n)
    for i = 1, n do
        list[i] = i % 2 == 0 and i * 7919 or i / 7
    end
    return list
end

local function strings(n)
    local list = yyjson.new_array(n)
    for i = 1, n do
        list[i] = ("The quick brown fox jumps over the lazy dog, line " .. i .. ".\n"):rep(4)
    end
    return list
end

local function plain(n)
    local list = {}
    for i = 1, n do
        list[i] = i
    end
    return list
end

local docs = {
    { "1 record", records(1) },
    { "100 records", records(100) },
    { "10,000 records", records(10000) },
    { "10,000 numbers", numbers(10000) },
    { "1,000 strings", strings(1000) },
    { "unmarked list of 10,000", plain(10000) },
}

local function run(fn, value, calls)
    local start = os.clock()
    for _ = 1, calls do
        fn(value)
    end
    return (os.clock() - start) / calls * 1e6
end

-- Microseconds a call, the best of ROUNDS. The two take turns, so other load on the machine meets both.
local function compare(ours, theirs, value)
    local calls, best, other = 1, math.huge, math.huge
    while run(ours, value, calls) * calls < seconds * 1e6 / ROUNDS do
        calls = calls * 2
    end
    for _ = 1, ROUNDS do
        collectgarbage()
        best = math.min(best, run(ours, value, calls))
        if theirs then
            collectgarbage()
            other = math.min(other, run(theirs, value, calls))
        end
    end
    return best, other
end

print(("%s, yyjson %s, lua-cjson %s"):format(jit and jit.version or _VERSION, yyjson._VERSION, has_cjson and cjson._VERSION or "absent"))
print("| Document | Bytes | encode, us | cjson, us | ratio | decode, us | cjson, us | ratio |")
print("|---|---|---|---|---|---|---|---|")
for _, doc in ipairs(docs) do
    local name, value = doc[1], doc[2]
    local json = assert(yyjson.encode(value))
    local enc, cenc = compare(yyjson.encode, has_cjson and cjson.encode, value)
    local dec, cdec = compare(yyjson.decode, has_cjson and cjson.decode, json)
    if has_cjson then
        print(("| %s | %d | %.2f | %.2f | %.1f | %.2f | %.2f | %.1f |"):format(name, #json, enc, cenc, cenc / enc, dec, cdec, cdec / dec))
    else
        print(("| %s | %d | %.2f | - | - | %.2f | - | - |"):format(name, #json, enc, dec))
    end
end
