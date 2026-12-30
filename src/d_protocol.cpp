/*
** d_protocol.cpp
**
** Basic network packet creation routines and simple IFF parsing
**
**---------------------------------------------------------------------------
**
** Copyright 1998-2016 Marisa Heit
** Copyright 2016 Christoph Oelckers
** Copyright 2017-2025 GZDoom Maintainers and Contributors
** Copyright 2025-2026 UZDoom Maintainers and Contributors
**
** SPDX-License-Identifier: GPL-3.0-or-later
**
**---------------------------------------------------------------------------
**
** Code written prior to 2026 is also licensed under:
**
** SPDX-License-Identifier: BSD-3-Clause
**
**---------------------------------------------------------------------------
**
*/

#include "d_protocol.h"
#include "d_net.h"
#include "doomstat.h"
#include "cmdlib.h"
#include "serializer.h"

FSerializer& Serialize(FSerializer& arc, const char* key, usercmd_t& cmd, usercmd_t* def)
{
	// This used packed data with the old serializer but that's totally counterproductive when
	// having a text format that is human-readable. So this compression has been undone here.
	// The few bytes of file size it saves are not worth the obfuscation.

	if (arc.BeginObject(key))
	{
		arc("buttons", cmd.buttons)
			("pitch", cmd.pitch)
			("yaw", cmd.yaw)
			("roll", cmd.roll)
			("forwardmove", cmd.forwardmove)
			("sidemove", cmd.sidemove)
			("upmove", cmd.upmove)
			.EndObject();
	}
	return arc;
}

void UnpackUserCmd(usercmd_t& cmd, const usercmd_t* basis, ByteReader& stream)
{
	if (basis != nullptr)
	{
		if (basis != &cmd)
			memcpy(&cmd, basis, sizeof(usercmd_t));
	}
	else
	{
		memset(&cmd, 0, sizeof(usercmd_t));
	}

	const auto flags = ReadInt8(stream);
	if (flags)
	{
		// We can support up to 29 buttons using 1 to 4 bytes to store them. The most
		// significant bit of each button byte is a flag to indicate whether or not more buttons
		// should be read in excluding the last one which supports all 8 bits.
		if (flags & UCMDF_BUTTONS)
		{
			uint8_t in = ReadInt8(stream);
			uint32_t buttons = (cmd.buttons & ~0x7F) | (in & 0x7F);
			if (in & MoreButtons)
			{
				in = ReadInt8(stream);
				buttons = (buttons & ~(0x7F << 7)) | ((in & 0x7F) << 7);
				if (in & MoreButtons)
				{
					in = ReadInt8(stream);
					buttons = (buttons & ~(0x7F << 14)) | ((in & 0x7F) << 14);
					if (in & MoreButtons)
					{
						in = ReadInt8(stream);
						buttons = (buttons & ~(0xFF << 21)) | (in << 21);
					}
				}
			}
			cmd.buttons = buttons;
		}
		if (flags & UCMDF_PITCH)
			cmd.pitch = ReadInt16(stream);
		if (flags & UCMDF_YAW)
			cmd.yaw = ReadInt16(stream);
		if (flags & UCMDF_FORWARDMOVE)
			cmd.forwardmove = ReadInt16(stream);
		if (flags & UCMDF_SIDEMOVE)
			cmd.sidemove = ReadInt16(stream);
		if (flags & UCMDF_UPMOVE)
			cmd.upmove = ReadInt16(stream);
		if (flags & UCMDF_ROLL)
			cmd.roll = ReadInt16(stream);
	}
}

void PackUserCmd(const usercmd_t& cmd, const usercmd_t* basis, ByteWriter& stream)
{
	uint8_t flags = 0u;
	usercmd_t blank;
	if (basis == nullptr)
	{
		memset(&blank, 0, sizeof(blank));
		basis = &blank;
	}

	stream.Reserve<uint8_t>("flags");
	uint32_t buttons_changed = cmd.buttons ^ basis->buttons;
	if (buttons_changed != 0)
	{
		uint8_t bytes[4] = {  uint8_t(cmd.buttons       & 0x7F),
							uint8_t((cmd.buttons >> 7)  & 0x7F),
							uint8_t((cmd.buttons >> 14) & 0x7F),
							uint8_t((cmd.buttons >> 21) & 0xFF) };

		flags |= UCMDF_BUTTONS;
		if (buttons_changed & 0xFFFFFF80)
		{
			bytes[0] |= MoreButtons;
			if (buttons_changed & 0xFFFFC000)
			{
				bytes[1] |= MoreButtons;
				if (buttons_changed & 0xFFE00000)
					bytes[2] |= MoreButtons;
			}
		}
		WriteInt8(stream, bytes[0]);
		if (bytes[0] & MoreButtons)
		{
			WriteInt8(stream, bytes[1]);
			if (bytes[1] & MoreButtons)
			{
				WriteInt8(stream, bytes[2]);
				if (bytes[2] & MoreButtons)
					WriteInt8(stream, bytes[3]);
			}
		}
	}
	if (cmd.pitch != basis->pitch)
	{
		flags |= UCMDF_PITCH;
		WriteInt16(stream, cmd.pitch);
	}
	if (cmd.yaw != basis->yaw)
	{
		flags |= UCMDF_YAW;
		WriteInt16(stream, cmd.yaw);
	}
	if (cmd.forwardmove != basis->forwardmove)
	{
		flags |= UCMDF_FORWARDMOVE;
		WriteInt16(stream, cmd.forwardmove);
	}
	if (cmd.sidemove != basis->sidemove)
	{
		flags |= UCMDF_SIDEMOVE;
		WriteInt16(stream, cmd.sidemove);
	}
	if (cmd.upmove != basis->upmove)
	{
		flags |= UCMDF_UPMOVE;
		WriteInt16(stream, cmd.upmove);
	}
	if (cmd.roll != basis->roll)
	{
		flags |= UCMDF_ROLL;
		WriteInt16(stream, cmd.roll);
	}

	// Write the packing bits
	stream.WriteReserved<uint8_t>("flags", flags);
}

void WriteUserCmdMessage(const usercmd_t& cmd, const usercmd_t* basis, ByteWriter& stream)
{
	if (basis == nullptr)
	{
		if (cmd.buttons
			|| cmd.pitch || cmd.yaw || cmd.roll
			|| cmd.forwardmove || cmd.sidemove || cmd.upmove)
		{
			WriteInt8(stream, DEM_USERCMD);
			PackUserCmd(cmd, basis, stream);
			return;
		}
	}
	else if (cmd.buttons != basis->buttons
			|| cmd.yaw != basis->yaw || cmd.pitch != basis->pitch || cmd.roll != basis->roll
			|| cmd.forwardmove != basis->forwardmove || cmd.sidemove != basis->sidemove || cmd.upmove != basis->upmove)
	{
		WriteInt8(stream, DEM_USERCMD);
		PackUserCmd(cmd, basis, stream);
		return;
	}

	WriteInt8(stream, DEM_EMPTYUSERCMD);
}

// Reads through the user command without actually setting any of its info. Used to get the size
// of the command when getting the length of the stream.
void SkipUserCmdMessage(ByteReader& stream)
{
	while (true)
	{
		const auto type = ReadInt8(stream);
		if (type == DEM_USERCMD)
		{
			const auto flags = ReadInt8(stream);
			if (flags & UCMDF_BUTTONS)
			{
				if (ReadInt8(stream) & MoreButtons)
				{
					if (ReadInt8(stream) & MoreButtons)
					{
						if (ReadInt8(stream) & MoreButtons)
							SkipInt8(stream);
					}
				}
			}
			if (flags & UCMDF_PITCH)
				SkipInt16(stream);
			if (flags & UCMDF_YAW)
				SkipInt16(stream);
			if (flags & UCMDF_FORWARDMOVE)
				SkipInt16(stream);
			if (flags & UCMDF_SIDEMOVE)
				SkipInt16(stream);
			if (flags & UCMDF_UPMOVE)
				SkipInt16(stream);
			if (flags & UCMDF_ROLL)
				SkipInt16(stream);
			break;
		}
		else if (type == DEM_EMPTYUSERCMD)
		{
			break;
		}
		else
		{
			Net_SkipCommand(type, stream);
		}
	}
}

void ReadUserCmdMessage(ByteReader& stream, int player, int tic)
{
	const int ticMod = tic % BACKUPTICS;

	auto& curTic = ClientStates[player].Tics[ticMod];
	usercmd_t& ticCmd = curTic.Command;

	// Skip until we reach the player command. Event data will get read off once the
	// tick is actually executed.
	int type = DEM_BAD;
	while ((type = ReadInt8(stream)) != DEM_USERCMD && type != DEM_EMPTYUSERCMD)
		Net_SkipCommand(type, stream);

	curTic.Data.Reset();
	curTic.Data.WriteBytes(stream.GetParsed());

	if (type == DEM_USERCMD)
	{
		UnpackUserCmd(ticCmd,
			tic > 0 ? &ClientStates[player].Tics[(tic - 1) % BACKUPTICS].Command : nullptr, stream);
	}
	else
	{
		if (tic > 0)
			memcpy(&ticCmd, &ClientStates[player].Tics[(tic - 1) % BACKUPTICS].Command, sizeof(ticCmd));
		else
			memset(&ticCmd, 0, sizeof(ticCmd));
	}
}

void RunPlayerCommands(int player, int tic)
{
	// We don't have the full command yet, so don't run it.
	if (gametic % TicDup)
		return;

	ByteReader stream = { ClientStates[player].Tics[tic % BACKUPTICS].Data.GetStream() };
	while (!stream.EndOfStream())
		Net_DoCommand(ReadInt8(stream), stream, player);
}

// Demo related functionality

// Write the header of an IFF chunk and leave space
// for the length field.
void StartChunk(ByteWriter& stream, int id)
{
	WriteInt32(stream, id);
	if (!stream.Reserve<int32_t>("chunksize"))
		I_FatalError("Failed to reserve size data for demo file");
	stream.Mark();
}

// Write the length field for the chunk and insert
// pad byte if the chunk is odd-sized (some old systems
// expected streams to always be even sized).
void FinishChunk(ByteWriter& stream)
{
	const size_t total = stream.Size(true);
	stream.UndoMark();
	if (!stream.WriteReserved<int32_t>("chunksize", total))
		I_FatalError("Failed to write size data for demo file");
	if (total & 1)
		WriteInt8(stream, 0);
}

// Skip past an unknown chunk. *stream should be
// pointing to the chunk's length field.
void SkipChunk(ByteReader& stream)
{
	const auto total = ReadInt32(stream);
	stream.SkipBytes(total);
	if (total & 1)
		SkipInt8(stream);
}
