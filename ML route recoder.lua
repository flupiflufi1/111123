script_name("SAMP Route Recorder")
script_authors("Shamanije")
script_description("Route recording system for RakBot, but this one can record Incar Sync!!!")
script_version("1.2")

local memory = require 'memory'
local font_flag = require('moonloader').font_flag
local my_font = renderCreateFont('Verdana', 11, font_flag.BOLD + font_flag.SHADOW)

if not doesDirectoryExist('moonloader/rakbotRoutes') then
	createDirectory('moonloader/rakbotRoutes')
end

local counter = 1
local active = 0
local pdata = {}
local fname = ''

function main()
	if not isSampLoaded() or not isSampfuncsLoaded() then return end
	while not isSampAvailable() do wait(100) end
	sampRegisterChatCommand('rec', record)
	sampRegisterChatCommand('stop', stop)
	while true do
		if isKeyJustPressed(0x79) then
			record('route')
		end
		if isKeyJustPressed(0x7A) then
			stop()
		end
		if active ~= 0 then
			boxRender()
		end
		wait(0)
	end
end

function record(filename)
	fname = filename
	if active ~= 0 then
		active = 0
		saveIni('moonloader/rakbotRoutes/'..filename..'.rt', pdata)
		printStringNow('saved file \"'..filename..'.rt\"', 1500)
		pdata = {}
	else
		counter = 1
		if isCharInAnyCar(PLAYER_PED) then
			active = 1
			lua_thread.create(function()
				while active == 1 do
					getIncarPacketData()
					wait(50)
				end
			end)
		else
			active = 2
			lua_thread.create(function()
				while active == 2 do
					getOnfootPacketData()
					wait(48)
				end
			end)
		end
	end
end

function stop()
	if active ~= 0 then
		active = 0
		pdata = {}
		counter = 1
	end
end

function getIncarPacketData()
	local vehptr = allocateMemory(63)
	local _, pid = sampGetPlayerIdByCharHandle(PLAYER_PED)
	sampStorePlayerIncarData(pid, vehptr)
	pdata[counter] = {}
	pdata[counter].packetId = 200
	pdata[counter].lr = memory.getuint16(vehptr + 2)
	pdata[counter].ud = memory.getuint16(vehptr + 4)
	pdata[counter].keys = memory.getuint16(vehptr + 6)
	pdata[counter].qw = memory.getfloat(vehptr + 8)
	pdata[counter].qx = memory.getfloat(vehptr + 12)
	pdata[counter].qy = memory.getfloat(vehptr + 16)
	pdata[counter].qz = memory.getfloat(vehptr + 20)
	pdata[counter].x = memory.getfloat(vehptr + 24)
	pdata[counter].y = memory.getfloat(vehptr + 28)
	pdata[counter].z = memory.getfloat(vehptr + 32)
	pdata[counter].sx = memory.getfloat(vehptr + 36)
	pdata[counter].sy = memory.getfloat(vehptr + 40)
	pdata[counter].sz = memory.getfloat(vehptr + 44)
	pdata[counter].gear = memory.getuint8(vehptr + 56)
	getAimPacketData()
	freeMemory(vehptr)
	counter = counter + 1
end

function getOnfootPacketData()
	local ftptr = allocateMemory(68)
	local _, pid = sampGetPlayerIdByCharHandle(PLAYER_PED)
	sampStorePlayerOnfootData(pid, ftptr)
	pdata[counter] = {}
	pdata[counter].packetId = 207
	pdata[counter].lr = memory.getuint16(ftptr)
	pdata[counter].ud = memory.getuint16(ftptr + 2)
	pdata[counter].keys = memory.getuint16(ftptr + 4)
	pdata[counter].x = memory.getfloat(ftptr + 6)
	pdata[counter].y = memory.getfloat(ftptr + 10)
	pdata[counter].z = memory.getfloat(ftptr + 14)
	pdata[counter].qw = memory.getfloat(ftptr + 18)
	pdata[counter].qx = memory.getfloat(ftptr + 22)
	pdata[counter].qy = memory.getfloat(ftptr + 26)
	pdata[counter].qz = memory.getfloat(ftptr + 30)
	pdata[counter].sa = memory.getuint8(ftptr + 37)
	pdata[counter].sx = memory.getfloat(ftptr + 38)
	pdata[counter].sy = memory.getfloat(ftptr + 42)
	pdata[counter].sz = memory.getfloat(ftptr + 46)
	pdata[counter].anim = memory.getuint16(ftptr + 64)
	pdata[counter].flags = memory.getuint16(ftptr + 66)
	getAimPacketData(counter)
	freeMemory(ftptr)
	counter = counter + 1
end

function getAimPacketData()
	local aimptr = allocateMemory(31)
	local _, pid = sampGetPlayerIdByCharHandle(PLAYER_PED)
	sampStorePlayerAimData(pid, aimptr)
	pdata[counter].mode = memory.getuint8(aimptr)
	pdata[counter].cx = memory.getfloat(aimptr + 1)
	pdata[counter].cy = memory.getfloat(aimptr + 5)
	pdata[counter].cz = memory.getfloat(aimptr + 9)
	pdata[counter].px = memory.getfloat(aimptr + 13)
	pdata[counter].py = memory.getfloat(aimptr + 17)
	pdata[counter].pz = memory.getfloat(aimptr + 21)
	pdata[counter].az = memory.getfloat(aimptr + 25)
	pdata[counter].zoom = memory.getuint8(aimptr + 29)
	pdata[counter].wstate = memory.getuint8(aimptr + 30)
	pdata[counter].unk = memory.getuint8(aimptr + 31)
	freeMemory(aimptr)
end

function saveIni(fileName, data)
	local file = assert(io.open(fileName, 'w+b'), 'error loading file ' .. fileName)
	local contents = ''
	for section, param in pairs(data) do
		contents = contents .. ('[%s]\n'):format(section)
		for key, value in pairs(param) do
			contents = contents .. ('%s=%s\n'):format(key, tostring(value))
		end
		contents = contents .. '\n'
	end
	file:write(contents)
	file:close()
end

function boxRender()
	local att = false
	local x, y = getScreenResolution()
	local mode = isCharInAnyCar(PLAYER_PED) and 'InCar' or 'OnFoot'
	if counter > 3000 then
		att = true
	end
	renderDrawBoxWithBorder(x/16, y/2, renderGetFontDrawTextLength(my_font, 'Название машрута: '..fname..'.rt') + 30, att and 110 or 70, 0xa0adadad, 5, 0xf0757575)
	renderFontDrawText(my_font, 'Название маршрута: '..fname..'.rt\nПрогресс: '..counter..'\nТип: '..mode, x/16 + 10, y/2 + 10, 0xffffffff)
	if att then
		renderFontDrawText(my_font, 'Слишком много пакетов.\nВозможен краш!', x/16 + 10, y/2 + 65, 0xfff57c7a)
	end
end