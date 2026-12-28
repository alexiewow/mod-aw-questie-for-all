-- Standalone diagnostic receiver (Lua 5.1 / WoW 3.3.5a).
-- Never consult Questie; never send mutation operations.
local P = { rows = {}, valid = false, seq = 0, tries = 0 }
AWQuestieCatalogueProbe = P
local MAX_CHUNKS, MAX_BYTES = 512, 81920
local function say(s) print("AWQ: " .. s) end
local function invalidate()
    P.rows, P.valid, P.assembly = {}, false, nil
end
local function nonce()
    P.serial = (P.serial or 0) + 1
    return string.format("q%08x-%d", math.floor(GetTime()*1000)%4294967296, P.serial)
end
local function hello(manual)
    if manual then P.tries = 0 end
    if P.tries >= 3 then return end
    P.tries = P.tries + 1
    invalidate()
    P.nonce, P.epoch, P.seq, P.retry = nonce(), nil, 0, false
    P.last = GetTime()
    SendAddonMessage("AWQ", "1\tHELLO\t" .. P.nonce, "WHISPER", UnitName("player"))
end
local function recover()
    invalidate()
    P.retry = true
end
local function uint(s, max)
    if not s or not s:match("^%d+$") or #s > 10 then return end
    local n = tonumber(s)
    if n and n <= max then return n end
end
local function newer(a,b)
    return not b or #a > #b or (#a == #b and a > b)
end
local function hexdecode(s)
    if #s%2 ~= 0 or s:find("[^0-9a-f]") then return nil end
    return (s:gsub("..", function(x) return string.char(tonumber(x,16)) end))
end
local function keytype(key)
    if key:match("^M%d+$") and #key <= 21 then return "M" end
    local guid, id = key:match("^Q(%d+):(%d+)$")
    if guid and #guid <= 20 and uint(id,4294967295) and id ~= "0" then return "Q", guid end
end
local function apply(a)
    local data = table.concat(a.parts)
    local rows, seen = {}, {}
    if a.mode == "D" then for k,v in pairs(P.rows) do rows[k]=v end end
    local endpos = 0
    for key,value,stop in data:gmatch("([^|=]+)=([^|=]*)|()") do
        if not keytype(key) or seen[key] or #value > 4096 then return nil end
        if endpos + #key + #value + 2 ~= stop - 1 then return nil end
        endpos, seen[key] = stop-1, true
        if #value == 0 then
            if a.mode == "F" or not rows[key] then return nil end
            rows[key] = nil
        else
            if value:find("[^%w,;?%-]") then return nil end
            rows[key] = value
        end
    end
    if endpos ~= #data then return nil end
    local members, quests = 0, 0
    for key,v in pairs(rows) do
        local kind, guid = keytype(key)
        if kind == "M" then
            local name,ready,role = v:match("^([0-9a-f]*),([01]),([BH?])$")
            if not name or not hexdecode(name) or (ready=="0" and role~="?") then return nil end
            members = members+1
        else
            local member = rows["M"..guid]
            if not member or not member:match(",1,[BH]$") then return nil end
            local head, tail = v:match("^([^;]+)(.*)$")
            local life,slot,zone,level,flags,tmpl,status,title = head:match(
                "^(%d+),(%d+),(-?%d+),(-?%d+),(%d+),([01]),([01]),([0-9a-f]*)$")
            if not uint(life,4) or not uint(slot,24) or not zone or not level or
                not uint(flags,4294967295) or not tmpl or not status or #title>512 or not hexdecode(title) then return nil end
            local consumed,conditions=0,0
            for part in tail:gmatch(";([^;]+)") do
                local kind,slot2,target,required,actual,satisfied=part:match(
                    "^(%d+),(%d+),(%d+),(-?%d+),([^,]+),([01?])$")
                if not uint(kind,8) or not uint(slot2,5) or not uint(target,4294967295) or not required or
                    not (actual=="?" or actual:match("^-?%d+$")) or not satisfied then return nil end
                if kind=="7" and actual~="?" then return nil end
                consumed=consumed+#part+1; conditions=conditions+1
            end
            if consumed~=#tail or conditions>16 then return nil end
            quests=quests+1
        end
    end
    if members < 1 or members > 5 or quests > 125 then return nil end
    return rows
end
function P.Receive(prefix, msg, channel, sender)
    if prefix ~= "AWQ" or channel ~= "WHISPER" or sender ~= UnitName("player") or #msg > 236 then return end
    local n,e = msg:match("^1\tWELCOME\t([%w_-]+)\t(%d+)$")
    if n then
        if n ~= P.nonce or #e > 20 or e == "0" or not newer(e,P.epoch) then return end
        invalidate()
        P.epoch, P.seq, P.last, P.retry = e, 0, GetTime(), false
        return
    end
    local kind, epoch, rest = msg:match("^1\t([A-Z]+)\t(%d+)\t?(.*)$")
    if not kind or epoch ~= P.epoch then return end
    if kind == "DISABLED" or kind == "ERROR" then
        invalidate(); P.epoch=nil; P.retry=false; P.tries=3
        say(kind .. " " .. rest); return
    end
    if kind == "HEARTBEAT" then
        if uint(rest,4294967295) ~= P.seq or not P.valid then recover() else P.last=GetTime() end
        return
    end
    local seq, tail = rest:match("^(%d+)\t(.*)$")
    seq = uint(seq,4294967295)
    if not seq then return end
    if seq <= P.seq then return end
    if seq ~= P.seq+1 then recover(); return end
    if kind == "BEGIN" then
        local mode, count = tail:match("^([FD])\t(%d+)$")
        count = uint(count,MAX_CHUNKS)
        if not count or P.assembly or (mode=="D" and not P.valid) then recover(); return end
        P.assembly = {seq=seq, mode=mode, count=count, parts={}, bytes=0}
        P.last=GetTime()
    elseif kind == "CHUNK" then
        local a=P.assembly
        local idx,part=tail:match("^(%d+)\t(.*)$")
        idx=uint(idx,MAX_CHUNKS)
        if not a or not idx or idx~=#a.parts+1 or idx>a.count or #part>160 or
            #part==0 or a.bytes+#part>MAX_BYTES then recover(); return end
        a.parts[idx]=part; a.bytes=a.bytes+#part; P.last=GetTime()
    elseif kind == "END" then
        local a=P.assembly
        if not a or uint(tail,MAX_CHUNKS)~=a.count or #a.parts~=a.count then recover(); return end
        local rows=apply(a)
        if not rows then recover(); return end
        P.rows, P.seq, P.valid, P.assembly, P.last, P.tries, P.retry=rows,seq,true,nil,GetTime(),0,false
        local m,q=0,0
        for k in pairs(rows) do if k:sub(1,1)=="M" then m=m+1 else q=q+1 end end
        say(a.mode .. " baseline " .. seq .. ": " .. m .. " members, " .. q .. " holdings")
    end
end
local frame=CreateFrame("Frame")
frame:RegisterEvent("CHAT_MSG_ADDON")
frame:RegisterEvent("PLAYER_ENTERING_WORLD")
frame:SetScript("OnEvent",function(_,event,...)
    if event=="CHAT_MSG_ADDON" then P.Receive(...) else hello(true) end
end)
frame:SetScript("OnUpdate",function()
    if P.tries < 3 and P.last and GetTime()-P.last > (P.assembly and 30 or (P.valid and 25 or 5)) then recover() end
    if P.retry and P.tries<3 and (not P.last or GetTime()-P.last>=3) then
        P.retry=false; hello(false)
    end
end)
SLASH_AWQUESTIEPROBE1="/awq"
SlashCmdList.AWQUESTIEPROBE=function(cmd)
    if cmd=="dump" then
        if not P.valid then say("No authoritative baseline"); return end
        local keys={}
        for k in pairs(P.rows) do keys[#keys+1]=k end
        table.sort(keys)
        for _,k in ipairs(keys) do say(k.."="..P.rows[k]) end
    elseif cmd:match("^quest %d+$") then
        if not P.valid then say("No authoritative baseline"); return end
        local id=cmd:match("%d+$")
        local found=false
        local kinds={"Creature","Gameobject","Unknown credit","Item","Player kills","Exploration/event","Reputation","Required money","Timer (ms)"}
        local lives={"Unknown","Incomplete","Complete","Failed","Other"}
        for key,row in pairs(P.rows) do
            local guid,q=key:match("^Q(%d+):(%d+)$")
            if q==id then
                found=true
                local head,tail=row:match("^([^;]+)(.*)$")
                local life,_,_,_,_,_,_,title=head:match("^(%d+),(%d+),(-?%d+),(-?%d+),(%d+),([01]),([01]),([0-9a-f]*)$")
                local name=P.rows["M"..guid]:match("^([0-9a-f]*),")
                say(hexdecode(name)..": "..hexdecode(title).." ("..lives[tonumber(life)+1]..")")
                for condition in tail:gmatch(";([^;]+)") do
                    local kind,slot,target,required,actual,satisfied=condition:match("^(%d+),(%d+),(%d+),(-?%d+),([^,]+),([01?])$")
                    say("  "..kinds[tonumber(kind)+1].." "..target.." slot "..slot..": "..actual.."/"..required.." satisfied="..satisfied)
                end
            end
        end
        if not found then say("Quest "..id.." not in current ready catalogue") end
    elseif cmd=="resync" then
        if P.epoch and P.nonce then
            invalidate(); P.tries=1; P.last=GetTime()
            SendAddonMessage("AWQ","1\tRESYNC\t"..P.nonce,"WHISPER",UnitName("player"))
        else hello(true) end
    else say("Use /awq quest 62, /awq dump or /awq resync") end
end
