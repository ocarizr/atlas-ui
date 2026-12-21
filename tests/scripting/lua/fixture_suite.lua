local unit, _, source = ...
local clamp = source("clamp")

local pure = {}
local cases = {
    { "negative", -5, 0 },
    { "inside", 4, 4 },
    { "above_limit", 12, 10 },
}
for _, case in ipairs(cases) do
    pure["test_" .. case[1]] = function()
        local clamp_value = assert(load(clamp, "@clamp.lua", "t"))()
        unit.assertEquals(clamp_value(case[2], 10), case[3])
    end
end

return { { "TestClamp", pure } }
