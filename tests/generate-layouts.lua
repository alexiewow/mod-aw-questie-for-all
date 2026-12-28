-- Reproduce a deliberately narrow interoperability index for Questie-335.
-- Run from the extracted addon root. Only numeric typed objective identities
-- are emitted; no quest texts, counts, NPC/item data or map assets are used.
-- Use actual quest correction functions. The stand-ins for unrelated
-- metadata constants are NOT used as objective target identities.
local function loadLayouts(faction)
    local modules, compatCorrections = {}, {}
    local env = setmetatable({}, {__index=_G})
    local function module(name)
        modules[name] = modules[name] or {}
        return modules[name]
    end
    local function constants()
        return setmetatable({}, {__index=function(t,k)
            local value = 1000000000
            -- These placeholder constants are intentionally not allowed as IDs.
            rawset(t,k,value)
            return value
        end})
    end
    env.QuestieLoader = {
        ImportModule=function(_,n) return module(n) end,
        CreateModule=function(_,n) return module(n) end,
    }
    env.Questie = setmetatable({IsClassic=false,IsTBC=false,IsWotlk=true}, {__index=constants()})
    env.UnitFactionGroup = function() return faction end
    env.QuestieCompat = {
        WOW_PROJECT_ID=3, WOW_PROJECT_WRATH_CLASSIC=3,
        RegisterCorrection=function(name,fn)
            if name=="questData" then compatCorrections[#compatCorrections+1]=fn end
        end,
        RegisterBlacklist=function() end,
    }
    -- Same recursive merge used by the addon's compatibility correction registry.
    function env.QuestieCompat.Merge(target, source, override)
        if type(target) ~= "table" then target = {} end
        for k,v in pairs(source) do
            if type(v) == "table" then
                target[k] = env.QuestieCompat.Merge(target[k], v, override)
            elseif target[k] == nil or override then
                target[k] = v
            end
        end
        return target
    end
    setmetatable(module("l10n"), {__call=function(_,s) return s end})
    local db = module("QuestieDB")
    for _,k in ipairs({"raceKeys","classKeys","factionIDs","sortKeys","specialFlags","questFlags"}) do
        db[k] = constants()
    end
    module("ZoneDB").zoneIDs = constants()
    local prof = module("QuestieProfessions")
    for _,k in ipairs({"professionKeys","specializationKeys","rankNames"}) do prof[k]=constants() end
    local corrections=module("QuestieCorrections")
    corrections.itemObjectiveFirst={}
    corrections.killCreditObjectiveFirst={}
    corrections.questTooltipHints={}
    local function run(path) assert(loadfile(path,"t",env))() end
    run("Database/Wotlk/wotlkQuestDB.lua")
    db.questData=assert(load(db.questData,"questData","t",{}))()
    local qs=db.questData
    local function merge(tbl)
        for id, row in pairs(tbl) do
            assert(type(id)=="number" and type(row)=="table")
            qs[id]=qs[id] or {}
            for key,value in pairs(row) do qs[id][key]=value end
        end
    end
    for _,file in ipairs({"classicQuestFixes","tbcQuestFixes","wotlkQuestFixes"}) do
        run("Database/Corrections/"..file..".lua")
    end
    module("QuestieQuestFixes"):LoadMissingQuests()
    -- Automatic classic reputation fixes affect reward only, not objectives.
    for _,name in ipairs({"QuestieQuestFixes","QuestieTBCQuestFixes","QuestieWotlkQuestFixes"}) do
        merge(module(name):Load())
    end
    run("Compat/Corrections.lua")
    run("Compat/AzerothCoreQuestCorrections.lua")
    for _,fn in ipairs(compatCorrections) do merge(fn()) end
    for _,name in ipairs({"QuestieQuestFixes","QuestieTBCQuestFixes"}) do
        merge(module(name):LoadFactionFixes())
    end
    local result={}
    for id, row in pairs(qs) do
        local o=row[db.questKeys.objectives]
        if type(o)=="table" and not row[db.questKeys.triggerEnd]
            and not o[2] and not o[4] and not o[5] and not o[6]
            and not corrections.killCreditObjectiveFirst[id] then
            local ids, seen={}, {}
            local valid=true
            local function append(list,sign,first)
                if list then
                    for k in pairs(list) do
                        if type(k)~="number" or k<1 or k>#list or k%1~=0 then valid=false; return end
                    end
                    for i=1,#list do if not list[i] then valid=false; return end end
                end
                for _,target in ipairs(list or {}) do
                    local value=target[1]
                    if type(value)~="number" or value<=0 or value>=1000000000 or value%1~=0
                        or seen[sign*value] then valid=false; return end
                    seen[sign*value]=true
                    if first then table.insert(ids,1,sign*value)
                    else ids[#ids+1]=sign*value end
                end
            end
            append(o[1],1,false)
            append(o[3],-1,corrections.itemObjectiveFirst[id])
            if valid and #ids>=2 and #ids<=10 then result[id]=table.concat(ids,",") end
        end
    end
    return result
end
local a,h=loadLayouts("Alliance"),loadLayouts("Horde")
local ids={}
for id, sig in pairs(a) do if h[id]==sig then ids[#ids+1]=id end end
table.sort(ids)
print("// Generated by tests/generate-layouts.lua from the pinned Questie-335 data.")
print("// Numeric signatures only: positive NPC, negative item; objective order from QuestieDB.")
print("// Do not hand edit. Entries must agree on both faction correction paths.")
for _,id in ipairs(ids) do
    print("    {"..id..", {"..a[id].."}},")
end
