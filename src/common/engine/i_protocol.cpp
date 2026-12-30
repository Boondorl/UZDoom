/*
** i_protocol.cpp
**
** Basic network packet creation routines and simple IFF parsing
**
**---------------------------------------------------------------------------
**
** Copyright 1998-2016 Marisa Heit
** Copyright 2009-2016 Christoph Oelckers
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

#include "bytestream.h"
#include "i_protocol.h"
#include "engineerrors.h"
#include "cmdlib.h"

// Read

uint8_t ReadInt8(ByteReader& stream)
{
	uint8_t ret = 0u;
	if (!stream.Read<uint8_t>(ret))
		I_Error("Attempted to read past end of stream");
	return ret;
}

int16_t ReadInt16(ByteReader& stream)
{
	int16_t ret = 0;
	if (!stream.Read<int16_t>(ret))
		I_Error("Attempted to read past end of stream");
	return ret;
}

int32_t ReadInt32(ByteReader& stream)
{
	int32_t ret = 0;
	if (!stream.Read<int32_t>(ret))
		I_Error("Attempted to read past end of stream");
	return ret;
}

int64_t ReadInt64(ByteReader& stream)
{
	int64_t ret = 0;
	if (!stream.Read<int64_t>(ret))
		I_Error("Attempted to read past end of stream");
	return ret;
}

float ReadFloat(ByteReader& stream)
{
	float ret = 0.0f;
	if (!stream.Read<float>(ret))
		I_Error("Attempted to read past end of stream");
	return ret;
}

double ReadDouble(ByteReader& stream)
{
	double ret = 0.0;
	if (!stream.Read<double>(ret))
		I_Error("Attempted to read past end of stream");
	return ret;
}

FString ReadString(ByteReader& stream)
{
	std::string ret = {};
	if (!stream.ReadString(ret))
		I_Error("Attempted to read past end of stream");
	return ret;
}

// Write

void WriteInt8(ByteWriter& stream, uint8_t val)
{
	if (!stream.Write<uint8_t>(val))
		I_Error("Attempted to write past end of stream");
}

void WriteInt16(ByteWriter& stream, int16_t val)
{
	if (!stream.Write<int16_t>(val))
		I_Error("Attempted to write past end of stream");
}

void WriteInt32(ByteWriter& stream, int32_t val)
{
	if (!stream.Write<int32_t>(val))
		I_Error("Attempted to write past end of stream");
}

void WriteInt64(ByteWriter& stream, int64_t val)
{
	if (!stream.Write<int64_t>(val))
		I_Error("Attempted to write past end of stream");
}

void WriteFloat(ByteWriter& stream, float val)
{
	if (!stream.Write<float>(val))
		I_Error("Attempted to write past end of stream");
}

void WriteDouble(ByteWriter& stream, double val)
{
	if (!stream.Write<double>(val))
		I_Error("Attempted to write past end of stream");
}

void WriteString(ByteWriter& stream, const FString& string)
{
	if (!stream.WriteString(string.GetChars()))
		I_Error("Attempted to write past end of stream");
}

// Skip

void SkipInt8(ByteReader& stream, size_t amount)
{
	if (!stream.Skip<uint8_t>(amount))
		I_Error("Attempted to skip past end of stream");
}

void SkipInt16(ByteReader& stream, size_t amount)
{
	if (!stream.Skip<int16_t>(amount))
		I_Error("Attempted to skip past end of stream");
}

void SkipInt32(ByteReader& stream, size_t amount)
{
	if (!stream.Skip<int32_t>(amount))
		I_Error("Attempted to skip past end of stream");
}

void SkipInt64(ByteReader& stream, size_t amount)
{
	if (!stream.Skip<int64_t>(amount))
		I_Error("Attempted to skip past end of stream");
}

void SkipFloat(ByteReader& stream, size_t amount)
{
	if (!stream.Skip<float>(amount))
		I_Error("Attempted to skip past end of stream");
}

void SkipDouble(ByteReader& stream, size_t amount)
{
	if (!stream.Skip<double>(amount))
		I_Error("Attempted to skip past end of stream");
}

void SkipString(ByteReader& stream)
{
	if (!stream.SkipString())
		I_Error("Attempted to skip past end of stream");
}
