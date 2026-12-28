local root=assert(arg[1])
local clock, sent=1,{}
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
assert(#sent==1 and sent[1][1]=="AWQ")
local function r(s,sender,channel) p.Receive("AWQ",s,channel or "WHISPER",sender or "Pally") end
local function welcome(e) r("1\tWELCOME\t"..p.nonce.."\t"..e) end
local function txn(e,s,mode,data)
    local n=math.ceil(#data/160)
    r("1\tBEGIN\t"..e.."\t"..s.."\t"..mode.."\t"..n)
    for i=1,n do r("1\tCHUNK\t"..e.."\t"..s.."\t"..i.."\t"..data:sub((i-1)*160+1,i*160)) end
    r("1\tEND\t"..e.."\t"..s.."\t"..n)
end
r("1\tWELCOME\t"..p.nonce.."\t1","Shooter")
assert(not p.epoch)
welcome("2")
local first="M18446744073709551615=50616c6c79,1,H|M2=416c74,1,B|Q2:62=1,5,12,7,12,1,1,4d696e65;5,0,0,1,0,0|"
txn("2","1","F",first)
assert(p.valid and p.seq==1 and p.rows["M18446744073709551615"])
SlashCmdList.AWQUESTIEPROBE("quest 62")
r("1\tBEGIN\t2\t2\tD\t1")
r("1\tCHUNK\t2\t2\t1\tQ2:62=2,5,12,7,12,1,1,4d696e65;5,0,0,1,1,1|")
assert(p.seq==1 and p.rows["Q2:62"]:match("^1,"))
r("1\tEND\t2\t2\t1")
assert(p.seq==2 and p.rows["Q2:62"]:match("^2,"))
txn("2","3","D","Q2:62=|")
assert(p.valid and not p.rows["Q2:62"])
txn("2","3","D","M2=|")
assert(p.valid and p.rows.M2)
r("1\tBEGIN\t2\t5\tD\t1")
assert(not p.valid and p.retry)
welcome("3")
txn("3","1","F",first)
assert(p.valid)
r("1\tBEGIN\t3\t2\tD\t1")
r("1\tEND\t3\t2\t1")
assert(not p.valid)
welcome("4")
txn("4","1","F",first)
r("1\tDISABLED\t4")
assert(not p.valid and not p.epoch)
print("QFA.5a Lua atomic baseline, delta removal, spoofing, sequence gap, replay, incomplete transaction and disable passed")
