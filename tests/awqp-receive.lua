local root=assert(arg[1])
local clock,sent=1,{}
function GetTime() return clock end
function UnitName() return "Pally" end
function SendAddonMessage(...) sent[#sent+1]={...} end
local frame={}
function CreateFrame() return frame end
function frame:RegisterEvent() end
function frame:SetScript(k,v) self[k]=v end
SlashCmdList={}
dofile(root.."/tests/addon/AWQuestieProbe/AWQuestieProbe.lua")
local p=AWQuestieCatalogueProbe
frame:OnEvent("PLAYER_ENTERING_WORLD")
assert(#sent==1 and sent[1][1]=="AWQ" and sent[1][2]:match("^2\tHELLO\t[%w_-]+\tABANDON$"))
local function r(s,sender,channel) p.Receive("AWQ",s,channel or "WHISPER",sender or "Pally") end
local function welcome(e) r("2\tWELCOME\t"..p.nonce.."\t"..e) end
local function txn(e,s,mode,data)
    local n=math.ceil(#data/160)
    r("2\tBEGIN\t"..e.."\t"..s.."\t"..mode.."\t"..n)
    for i=1,n do r("2\tCHUNK\t"..e.."\t"..s.."\t"..i.."\t"..data:sub((i-1)*160+1,i*160)) end
    r("2\tEND\t"..e.."\t"..s.."\t"..n)
end
local roster="M18446744073709551615=50616c6c79,1,H,2,0|M2=416c74,1,B,8,0|"
local q1="1,1,1,5,12,7,12,1,1,4d696e65;5,0,0,1,0,0,?"
local q2="1,2,2,5,12,7,12,1,1,4d696e65;5,0,0,1,1,1,?"
local q3="2,1,1,5,12,7,12,1,1,4d696e65;5,0,0,1,0,0,?"
local first=roster.."Q2:62="..q1.."|"
r("2\tWELCOME\t"..p.nonce.."\t1","Shooter")
r("1\tWELCOME\t"..p.nonce.."\t1")
assert(not p.epoch)
welcome("2")
txn("2","1","F",first)
assert(p.valid and p.seq==1 and p.rows["M18446744073709551615"])
SlashCmdList.AWQUESTIEPROBE("quest 62")
r("2\tBEGIN\t2\t2\tD\t1")
r("2\tCHUNK\t2\t2\t1\tQ2:62="..q2.."|")
assert(p.seq==1 and p.rows["Q2:62"]==q1)
r("2\tEND\t2\t2\t1")
assert(p.seq==2 and p.rows["Q2:62"]==q2)
SlashCmdList.AWQUESTIEPROBE("policy all")
assert(sent[#sent][2]=="2\tPOLICY\t"..p.nonce.."\tall")
r("2\tPOLICY\t2\tall\tok")
assert(p.valid and p.seq==2)
local count=#sent
SlashCmdList.AWQUESTIEPROBE("policy all 2")
assert(#sent==count)
SlashCmdList.AWQUESTIEPROBE("meta 62")
assert(sent[#sent][2]=="2\tMETA\t"..p.nonce.."\t62")
-- 11 fields: empty area/completion/reward fields
local meta="2,0,2,0,0,4d696e65,4f626a6563746966,44c3a97461696c73,,,;5,0,0,53636f7574"
txn("2","3","D","T62="..meta.."|")
assert(p.valid and p.rows.T62==meta)
SlashCmdList.AWQUESTIEPROBE("show 62")
txn("2","4","D","R2:62=1,2,1|Q2:62="..q3.."|")
assert(p.valid and p.rows["Q2:62"]==q3)
txn("2","5","D","Q2:62=|R2:62=2,1,2|T62=|")
assert(p.valid and not p.rows["Q2:62"] and not p.rows.T62)
txn("2","6","D","R2:62=|")
assert(p.valid and not p.rows["R2:62"])
txn("2","6","D","M2=|")
assert(p.valid and p.rows.M2)
r("2\tBEGIN\t2\t8\tD\t1")
assert(not p.valid and p.retry)
welcome("3")
txn("3","1","F",first)
assert(p.valid)
txn("3","2","D","Q2:62=|") -- removal without reason
assert(not p.valid)
welcome("4")
txn("4","1","F",first)
txn("4","2","D","Q2:62="..q1.."|") -- revision replay
assert(not p.valid)
welcome("5")
txn("5","1","F",first)
txn("5","2","D","T99="..meta.."|")
assert(not p.valid)
welcome("6")
txn("6","1","F",first)
r("2\tBEGIN\t6\t2\tD\t1")
r("2\tEND\t6\t2\t1")
assert(not p.valid)
welcome("7")
txn("7","1","F",first)
-- Confirmed explicit and batch abandonment; never optimistically erase.
local countBefore=#sent
SlashCmdList.AWQUESTIEPROBE("abandon 62 Alt")
assert(#sent==countBefore and not p.operation)
SlashCmdList.AWQUESTIEPROBE("abandon 62 Alt confirm")
assert(p.operation and sent[#sent][2]=="2\tABANDON\t"..p.nonce.."\t7\t1\t62\t2:1:1")
local before=#sent
SlashCmdList.AWQUESTIEPROBE("abandon 62 Alt confirm")
assert(#sent==before)
r("2\tOP_RESULT\t7\t1\t62\t2\tabandoned","Shooter")
r("2\tOP_RESULT\t7\t2\t62\t2\tabandoned")
assert(p.operation and p.rows["Q2:62"])
r("2\tOP_RESULT\t7\t1\t62\t2\tnot-controlled")
assert(not p.operation and p.rows["Q2:62"])
welcome("8")
local caps=roster:gsub("416c74,1,B,8,0","416c74,1,B,8,1").."M3=426f74,1,B,2,1|"
txn("8","1","F",caps.."Q2:62="..q1.."|Q3:62="..q3.."|")
assert(p.valid)
SlashCmdList.AWQUESTIEPROBE("abandon 62 all confirm")
assert(sent[#sent][2]=="2\tABANDON\t"..p.nonce.."\t8\t2\t62\t2:1:1,3:2:1")
r("2\tOP_RESULT\t8\t2\t62\t2\tabandoned")
assert(p.operation and p.rows["Q2:62"])
r("2\tOP_RESULT\t8\t2\t62\t3\tnative-rejected")
assert(not p.operation and p.rows["Q3:62"])
txn("8","2","D","Q2:62=|R2:62=1,1,2|")
assert(p.valid and not p.rows["Q2:62"] and p.rows["Q3:62"])
r("2\tDISABLED\t8")
assert(not p.valid and not p.epoch)
print("QFA.5b Lua v2 atomic baseline/delta, metadata, token/revision, exact removal/reaccept, spoofing, gap, replay, invalid scope, incomplete transaction and disable passed")

print("QFA.7 Lua: capability mask, confirmation, exact targets/tokens, batch results, spoof/replay denial and authoritative removal passed")

-- v3 opt-in: preserve the existing catalogue transaction format and a
-- separate request-correlated metadata stream. No optimistic progress edits.
SlashCmdList.AWQUESTIEPROBE("v3")
assert(sent[#sent][2]:match("^3\tHELLO\t[%w_-]+\tABANDON$"))
r("3\tWELCOME\t"..p.nonce.."\t9\t3")
local function v3txn(e,s,mode,data)
    local n=math.ceil(#data/160)
    r("3\tBEGIN\t"..e.."\t"..s.."\t"..mode.."\t"..n)
    for i=1,n do r("3\tCHUNK\t"..e.."\t"..s.."\t"..i.."\t"..data:sub((i-1)*160+1,i*160)) end
    r("3\tEND\t"..e.."\t"..s.."\t"..n)
end
v3txn("9","1","F",first)
assert(p.valid and p.generation=="3")
SlashCmdList.AWQUESTIEPROBE("batch ids 62,76")
local b=p.batch.id
assert(sent[#sent][2]=="3\tMETA_BATCH\t"..p.nonce.."\t9\t"..b.."\tIDS\t62,76")
local function br(kind,tail,sender) r("3\t"..kind.."\t9\t"..b.."\t"..tail,sender) end
br("META_BEGIN","3\t2","Other")
assert(not p.batch.count)
br("META_BEGIN","3\t2")
br("META_ROW","62\tok\t1")
br("META_CHUNK","62\t1\t"..meta)
assert(not p.metadata["62"])
v3txn("9","2","D","Q2:62="..q2.."|")
br("META_END","62\t1")
assert(p.valid and p.seq==2 and p.metadata["62"]==meta and not p.rows.T62)
br("META_ROW","76\tdenied\t0")
br("META_END","76\t0")
br("META_DONE","2")
assert(not p.batch and p.metadata["62"]==meta and not p.metadata["76"])
SlashCmdList.AWQUESTIEPROBE("batch party");b=p.batch.id
br("META_BEGIN","3\t1")
br("META_ROW","76\tok\t2")
br("META_CHUNK","76\t2\t"..meta) -- gap: no partial publish, retain catalogue and prior rows
assert(not p.batch and p.valid and not p.metadata["76"] and p.metadata["62"]==meta)
SlashCmdList.AWQUESTIEPROBE("meta 62");b=p.batch.id
br("META_BEGIN","3\t1")
br("META_ROW","76\tok\t1") -- unexpected explicit ID
assert(not p.batch and p.valid and not p.metadata["76"])
r("3\tWELCOME\t"..p.nonce.."\t10\t4")
assert(not p.valid and not next(p.metadata) and p.generation=="4")
v3txn("10","1","F",first)
SlashCmdList.AWQUESTIEPROBE("batch party")
r("3\tMETA_BEGIN\t10\t"..p.batch.id.."\t4\t0")
r("3\tMETA_DONE\t10\t"..p.batch.id.."\t0")
assert(not p.batch and p.valid)
SlashCmdList.AWQUESTIEPROBE("v2")
assert(sent[#sent][2]:match("^2\tHELLO\t"))
print("QFA.9b Lua v3 batch receiver: explicit/party mode, spoof and gap rejection, independent catalogue, atomic records, denial, generation reset, empty batch and v2 fallback passed")
