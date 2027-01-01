-- Standalone diagnostic receiver (Lua 5.1 / WoW 3.3.5a).
-- Never consult Questie. Only explicit confirmed abandonment requests.
local P = { rows = {}, valid = false, seq = 0, tries = 0, version=2, metadata={} }
AWQuestieCatalogueProbe = P
local MAX_CHUNKS, MAX_BYTES = 512, 81920
local function say(s) print("AWQ: " .. s) end
local function invalidate()
    P.rows, P.valid, P.assembly, P.operation = {}, false, nil, nil
    P.batch, P.metadata = nil, {}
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
    SendAddonMessage("AWQ", P.version.."\tHELLO\t" .. P.nonce .. "\tABANDON", "WHISPER", UnitName("player"))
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
local function decimal(s)
    return s and #s<=20 and s:match("^[1-9]%d*$")
end
local function keytype(key)
    if key:match("^M%d+$") and #key <= 21 then return "M" end
    local id=key:match("^T(%d+)$")
    if uint(id,4294967295) and id~="0" then return "T",nil,id end
    local kind,guid,q = key:match("^([QR])(%d+):(%d+)$")
    if guid and #guid <= 20 and uint(q,4294967295) and q ~= "0" then return kind,guid,q end
end
local function split(s, delimiter)
    local result,start={},1
    while true do
        local pos=s:find(delimiter,start,true)
        if not pos then result[#result+1]=s:sub(start); return result end
        result[#result+1]=s:sub(start,pos-1)
        start=pos+1
    end
end
local function textfield(s,limit)
    return s and (s=="?" or (#s<=limit*2 and hexdecode(s)~=nil))
end
local function textvalue(s)
    return s=="?" and "(unavailable)" or hexdecode(s)
end
local function questrow(value)
    local head,tail=value:match("^([^;]+)(.*)$")
    if not head then return end
    local h=split(head,",")
    if #h~=10 or not decimal(h[1]) or not decimal(h[2]) or not uint(h[3],4) or not uint(h[4],24) or
       not h[5]:match("^-?%d+$") or not h[6]:match("^-?%d+$") or not uint(h[7],4294967295) or
       not h[8]:match("^[01]$") or not h[9]:match("^[01]$") or not textfield(h[10],256) then return end
    local consumed,conditions=0,{}
    for part in tail:gmatch(";([^;]+)") do
        local c=split(part,",")
        if #c~=7 or not uint(c[1],8) or not uint(c[2],5) or not uint(c[3],4294967295) or
           not c[4]:match("^-?%d+$") or not (c[5]=="?" or c[5]:match("^-?%d+$")) or
           not c[6]:match("^[01?]$") or not c[7]:match("^[RS?]$") or (c[1]=="7" and c[5]~="?") then return end
        consumed=consumed+#part+1; conditions[#conditions+1]=c
    end
    if consumed~=#tail or #conditions>16 then return end
    return h,conditions
end
local function metarow(value)
    local head,tail=value:match("^([^;]+)(.*)$")
    if not head then return end
    local h=split(head,",")
    if #h~=11 or not uint(h[1],255) or not uint(h[2],4294967295) or not uint(h[3],4294967295) or
        not h[4]:match("^[01]$") or not h[5]:match("^[01]$") then return end
    local limits={256,1024,2048,512,512,512}
    for i,limit in ipairs(limits) do if not textfield(h[i+5],limit) then return end end
    local consumed,labels=0,{}
    for part in tail:gmatch(";([^;]+)") do
        local c=split(part,",")
        if #c~=4 or not uint(c[1],8) or not uint(c[2],5) or not uint(c[3],4294967295) or
            not textfield(c[4],160) then return end
        consumed=consumed+#part+1; labels[#labels+1]=c
    end
    if consumed~=#tail or #labels>16 then return end
    return h,labels
end
local function removalrow(value)
    local token,rev,reason=value:match("^(%d+),(%d+),([012])$")
    if decimal(token) and decimal(rev) then return token,rev,reason end
end
local function apply(a)
    local data = table.concat(a.parts)
    local rows, seen = {}, {}
    if a.mode == "D" then for k,v in pairs(P.rows) do rows[k]=v end end
    local endpos = 0
    for key,value,stop in data:gmatch("([^|=]+)=([^|=]*)|()") do
        if not keytype(key) or seen[key] or #value > (key:sub(1,1)=="T" and 16384 or 4096) then return nil end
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
    local members,quests,metas,removals=0,0,0,0
    local held={}
    for key,v in pairs(rows) do
        local kind,guid,id=keytype(key)
        if kind=="M" then
            local name,ready,role,class,caps=v:match("^([0-9a-f]*),([01]),([BH?]),([^,]+),(%d+)$")
            if not name or not hexdecode(name) or (caps~="0" and caps~="1") or (caps=="1" and (ready~="1" or role~="B")) or
                (ready=="0" and (role~="?" or class~="?")) or
                (ready=="1" and (role=="?" or not uint(class,255))) then return nil end
            members=members+1
        elseif kind=="Q" then
            local member=rows["M"..guid]
            if not member or not member:match(",1,[BH],%d+,[01]$") then return nil end
            local h=questrow(v)
            if not h then return nil end
            local old=P.rows[key] and questrow(P.rows[key])
            if a.mode=="D" and old and seen[key] then
                if h[1]==old[1] then
                    if not newer(h[2],old[2]) then return nil end
                else
                    local r=rows["R"..guid..":"..id]
                    if not r or removalrow(r)~=old[1] or not newer(h[1],old[1]) then return nil end
                end
            end
            held[id]=true; quests=quests+1
        elseif kind=="R" then
            local token,revision,reason=removalrow(v)
            if not token or a.mode=="F" then return nil end
            if seen[key] then
                local old=P.rows["Q"..guid..":"..id]
                local h=old and questrow(old)
                if not h or h[1]~=token or h[2]~=revision then return nil end
                local current=rows["Q"..guid..":"..id]
                local ch=current and questrow(current)
                if current and (not ch or ch[1]==token) then return nil end
            end
            removals=removals+1
        elseif kind=="T" then
            if not metarow(v) then return nil end
            metas=metas+1
        else return nil end
    end
    for key in pairs(rows) do
        local kind,_,id=keytype(key)
        if kind=="T" and not held[id] then return nil end
    end
    -- Every withdrawn holding in a delta has an explicit removal observation.
    if a.mode=="D" then
        for key, old in pairs(P.rows) do
            local kind,guid,id=keytype(key)
            if kind=="Q" and not rows[key] then
                local r=rows["R"..guid..":"..id]
                if not r or removalrow(r)~=questrow(old)[1] then return nil end
            end
        end
    end
    if members<1 or members>5 or quests>125 or metas>1 or removals>125 then return nil end
    return rows
end
local function batchFail(reason)
    P.batch=nil
    say("Metadata batch failed: "..reason)
end
local function batchReceive(kind,rest)
    local id,tail=rest:match("^(%d+)\t(.*)$")
    local b=P.batch
    if not b or b.id~=id then return end
    b.last=GetTime()
    if kind=="META_ERROR" then batchFail(tail); return end
    if kind=="META_BEGIN" then
        local gen,n=tail:match("^(%d+)\t(%d+)$")
        n=uint(n,125)
        if gen~=P.generation or not n or b.count then batchFail("invalid begin"); return end
        b.count=n; return
    end
    if not b.count then batchFail("missing begin"); return end
    if kind=="META_DONE" then
        if b.row or uint(tail,125)~=b.count or b.finished~=b.count then batchFail("incomplete batch"); return end
        if b.expected then
            for q in pairs(b.expected) do if not b.seen[q] then batchFail("missing requested quest"); return end end
        end
        say("Metadata batch "..id..": "..b.finished.." records, "..b.ok.." ready, "..(b.finished-b.ok).." unavailable")
        P.batch=nil
        return
    end
    local q,data=tail:match("^(%d+)\t(.*)$")
    if not uint(q,4294967295) or q=="0" or (b.expected and not b.expected[q]) then batchFail("invalid quest"); return end
    if kind=="META_ROW" then
        local status,n=data:match("^([a-z]+)\t(%d+)$")
        n=uint(n,MAX_CHUNKS)
        if b.row or b.seen[q] or b.finished>=b.count or not n or
            not (status=="ok" and n>0 or (status=="denied" or status=="unavailable") and n==0) then
            batchFail("invalid row"); return
        end
        b.row={id=q,status=status,count=n,parts={},bytes=0}
    elseif kind=="META_CHUNK" then
        local idx,part=data:match("^(%d+)\t(.*)$")
        idx=uint(idx,MAX_CHUNKS)
        local row=b.row
        if not row or row.id~=q or not idx or idx~=#row.parts+1 or idx>row.count or #part<1 or #part>160
            or row.bytes+#part>MAX_BYTES then batchFail("invalid chunk"); return end
        row.parts[idx]=part;row.bytes=row.bytes+#part
    elseif kind=="META_END" then
        local row=b.row
        if not row or row.id~=q or uint(data,MAX_CHUNKS)~=row.count or #row.parts~=row.count then batchFail("invalid end"); return end
        if row.status=="ok" then
            local value=table.concat(row.parts)
            if not metarow(value) then batchFail("invalid metadata"); return end
            P.metadata[q]=value
            b.ok=b.ok+1
        else
            P.metadata[q]=nil
            say("Metadata "..q..": "..row.status)
        end
        b.seen[q]=true; b.finished=b.finished+1;b.row=nil
    end
end

local function requestBatch(mode,ids)
    if P.version~=3 or not P.valid or not P.generation then say("Select /awq v3 and wait for baseline"); return end
    if P.batch then say("Metadata batch pending"); return end
    local expected
    if mode=="IDS" then
        expected={}
        if not ids or ids=="" then say("Supply comma-separated quest IDs"); return end
        for _,id in ipairs(split(ids,",")) do
            if not id:match("^[1-9]%d*$") or not uint(id,4294967295) then say("Invalid quest ID"); return end
            expected[id]=true
        end
    end
    P.batchSerial=(P.batchSerial or 0)+1
    local id=tostring(P.batchSerial)
    local msg="3\tMETA_BATCH\t"..P.nonce.."\t"..P.epoch.."\t"..id.."\t"..mode..(ids and "\t"..ids or "")
    if #msg>236 then say("Request too large; use party mode or fewer IDs"); return end
    P.batch={id=id,seen={},expected=expected,finished=0,ok=0,last=GetTime()}
    SendAddonMessage("AWQ",msg,"WHISPER",UnitName("player"))
end

function P.Receive(prefix, msg, channel, sender)
    if prefix ~= "AWQ" or channel ~= "WHISPER" or sender ~= UnitName("player") or #msg > 236 then return end
    local n,e,gen
    if P.version==3 then n,e,gen=msg:match("^3\tWELCOME\t([%w_-]+)\t(%d+)\t(%d+)$")
    else n,e=msg:match("^2\tWELCOME\t([%w_-]+)\t(%d+)$") end
    if n then
        if P.version==3 and not decimal(gen) then return end
        if n ~= P.nonce or #e > 20 or e == "0" or not newer(e,P.epoch) then return end
        invalidate()
        P.epoch, P.seq, P.last, P.retry, P.generation = e, 0, GetTime(), false, gen
        return
    end
    local kind, epoch, rest = msg:match("^"..P.version.."\t([A-Z_]+)\t(%d+)\t?(.*)$")
    if not kind or epoch ~= P.epoch then return end
    if kind == "DISABLED" or kind == "ERROR" then
        invalidate(); P.epoch=nil; P.retry=false; P.tries=3
        say(kind .. " " .. rest); return
    end
    if kind == "POLICY" then
        local mode,status=rest:match("^([a-z]+)\t([a-z]+)$")
        if mode and status then say("Bot quest share preference "..mode..": "..status) end
        return
    end
    if kind=="OP_RESULT" then
        local id,quest,guid,status=rest:match("^(%d+)\t(%d+)\t(%d+)\t([a-z%-]+)$")
        local op=P.operation
        local allowed={abandoned=true,["native-rejected"]=true,["stale-instance"]=true,["stale-epoch"]=true,
            ["stale-scope"]=true,["not-party"]=true,["not-held"]=true,["not-controlled"]=true,
            ["human-target"]=true,["policy-denied"]=true,["unavailable-api"]=true,
            ["not-playerbot"]=true,["not-negotiated"]=true,["invalid-state"]=true,unavailable=true,replay=true,expired=true,busy=true}
        if not op or op.id~=id or op.quest~=quest or not guid or not op.targets[guid] or not allowed[status] then return end
        say("Abandon "..op.targets[guid].." quest "..quest..": "..status)
        op.targets[guid]=nil
        if not next(op.targets) then P.operation=nil end
        -- The authoritative transaction, not this acknowledgement, removes
        -- the holding. A success does not authorize local optimistic changes.
        return
    end
    if P.version==3 and (kind=="META_BEGIN" or kind=="META_ROW" or kind=="META_CHUNK" or kind=="META_END" or kind=="META_DONE" or kind=="META_ERROR") then
        batchReceive(kind,rest); return
    end
    if kind == "META_DENIED" then
        say("Metadata unavailable for quest "..rest); return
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
        local prior=P.rows
        P.rows, P.seq, P.valid, P.assembly, P.last, P.tries, P.retry=rows,seq,true,nil,GetTime(),0,false
        local m,q=0,0
        local reasons={["0"]="unknown",["1"]="rewarded",["2"]="abandoned"}
        for key,value in pairs(rows) do
            local kind,guid,id=keytype(key)
            if kind=="M" then m=m+1
            elseif kind=="Q" then q=q+1
            elseif kind=="R" and prior[key]~=value then
                local token,_,reason=removalrow(value)
                local member=rows["M"..guid] or prior["M"..guid]
                local name=member and hexdecode(member:match("^([0-9a-f]*),")) or guid
                say("Removed "..name.." quest "..id.." instance "..token.." ("..reasons[reason]..")")
            elseif kind=="T" and prior[key]~=value then say("Metadata ready: /awq show "..id) end
        end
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
    if P.batch and GetTime()-P.batch.last>30 then batchFail("timeout") end
    if P.operation and GetTime()-P.operation.started>20 then
        say("Abandon result timeout; refreshing catalogue (no automatic retry)")
        recover()
    end
    if P.tries < 3 and P.last and GetTime()-P.last > (P.assembly and 30 or (P.valid and 25 or 5)) then recover() end
    if P.retry and P.tries<3 and (not P.last or GetTime()-P.last>=3) then
        P.retry=false; hello(false)
    end
end)
SLASH_AWQUESTIEPROBE1="/awq"
SlashCmdList.AWQUESTIEPROBE=function(cmd)
    if cmd=="v3" or cmd=="v2" then
        P.version=tonumber(cmd:sub(2))
        hello(true)
    elseif cmd=="batch party" then
        requestBatch("PARTY_ONLY")
    elseif cmd:match("^batch ids ") then
        requestBatch("IDS",cmd:sub(11))
    elseif cmd=="dump" then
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
                local h,conditions=questrow(row)
                local name=P.rows["M"..guid]:match("^([0-9a-f]*),")
                say(hexdecode(name)..": "..textvalue(h[10]).." ("..lives[tonumber(h[3])+1]..
                    ") instance="..h[1].." revision="..h[2].." abandon="..(P.rows["M"..guid]:match(",1$") and "yes" or "no"))
                for _,c in ipairs(conditions) do
                    say("  "..kinds[tonumber(c[1])+1].." "..c[3].." slot "..c[2]..": "..c[5].."/"..c[4]..
                        " satisfied="..c[6].." class="..c[7])
                end
            end
        end
        if not found then say("Quest "..id.." not in current ready catalogue") end
    elseif cmd:match("^abandon ") then
        local id,name=cmd:match("^abandon (%d+) ([%w]+) confirm$")
        if not id or not uint(id,4294967295) or id=="0" then
            say("Use /awq abandon <questID> <character|all> confirm"); return
        end
        if not P.valid or P.assembly then say("Wait for authoritative baseline"); return end
        if P.operation then say("An abandonment request is pending"); return end
        local targets,fields={},{}
        for key,row in pairs(P.rows) do
            local guid,q=key:match("^Q(%d+):(%d+)$")
            if q==id then
                local member=P.rows["M"..guid]
                local hex,cap=member:match("^([0-9a-f]*),1,[BH],%d+,([01])$")
                local player=hex and hexdecode(hex)
                if player and ((name:lower()=="all" and cap=="1") or
                    (name:lower()~="all" and player:lower()==name:lower())) then
                    local h=questrow(row)
                    targets[guid]=player
                    fields[#fields+1]=guid..":"..h[1]..":"..h[2]
                end
            end
        end
        if #fields==0 then say("No matching active quest holding"); return end
        if #fields>4 then say("Too many targets"); return end
        table.sort(fields)
        P.opSerial=(P.opSerial or 0)+1
        local op=tostring(P.opSerial)
        local msg=P.version.."\tABANDON\t"..P.nonce.."\t"..P.epoch.."\t"..op.."\t"..id.."\t"..table.concat(fields,",")
        if #msg>236 then say("Request too large; select individual bots"); return end
        P.operation={id=op,quest=id,targets=targets,started=GetTime()}
        SendAddonMessage("AWQ",msg,"WHISPER",UnitName("player"))
    elseif cmd:match("^policy ") then
        local mode=cmd:match("^policy ([a-z]+)$")
        if mode~="default" and mode~="no" and mode~="strategy" and mode~="all" then
            say("Use /awq policy default|no|strategy|all"); return
        end
        if not P.valid then say("No authoritative baseline"); return end
        SendAddonMessage("AWQ",P.version.."\tPOLICY\t"..P.nonce.."\t"..mode,"WHISPER",UnitName("player"))
    elseif cmd:match("^meta %d+$") then
        local id=cmd:match("%d+$")
        if not P.valid then say("No authoritative baseline"); return end
        if P.version==3 then requestBatch("IDS",id)
        else SendAddonMessage("AWQ","2\tMETA\t"..P.nonce.."\t"..id,"WHISPER",UnitName("player")) end
    elseif cmd:match("^show %d+$") then
        local id=cmd:match("%d+$")
        local row=P.valid and (P.version==3 and P.metadata[id] or P.rows["T"..id])
        if not row then say("Request /awq meta "..id.." first"); return end
        local h,labels=metarow(row)
        local names={"Title","Objectives","Details","Area description","Completion text","Reward text"}
        say("Quest "..id.." locale="..h[1].." type="..h[2])
        for i,name in ipairs(names) do if h[i+5]~="" then say(name..": "..textvalue(h[i+5])) end end
        for _,c in ipairs(labels) do say("Label "..c[1]..":"..c[2].." target "..c[3]..": "..textvalue(c[4])) end
    elseif cmd=="resync" then
        if P.epoch and P.nonce then
            invalidate(); P.tries=1; P.last=GetTime()
            SendAddonMessage("AWQ",P.version.."\tRESYNC\t"..P.nonce,"WHISPER",UnitName("player"))
        else hello(true) end
    else say("Use /awq v3|v2, /awq batch party, /awq batch ids 62,76, /awq quest 62, /awq meta 62, /awq show 62, /awq dump, /awq policy all /awq abandon 62 Alt confirm or /awq resync") end
end
