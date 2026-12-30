/*
** i_protocol.h
**
**
**
**---------------------------------------------------------------------------
**
** Copyright 1998-2016 Marisa Heit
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

#ifndef __I_PROTOCOL_H__
#define __I_PROTOCOL_H__

#include "tarray.h"
#include "zstring.h"

class ByteReader;
class ByteWriter;

uint8_t ReadInt8(ByteReader& stream);
int16_t ReadInt16(ByteReader& stream);
int32_t ReadInt32(ByteReader& stream);
int64_t ReadInt64(ByteReader& stream);
float ReadFloat(ByteReader& stream);
double ReadDouble(ByteReader& stream);
FString ReadString(ByteReader& stream);

void WriteInt8(ByteWriter& stream, uint8_t val);
void WriteInt16(ByteWriter& stream, int16_t val);
void WriteInt32(ByteWriter& stream, int32_t val);
void WriteInt64(ByteWriter& stream, int64_t val);
void WriteFloat(ByteWriter& stream, float val);
void WriteDouble(ByteWriter& stream, double val);
void WriteString(ByteWriter& stream, const FString& string);

void SkipInt8(ByteReader& stream, size_t amount = 1u);
void SkipInt16(ByteReader& stream, size_t amount = 1u);
void SkipInt32(ByteReader& stream, size_t amount = 1u);
void SkipInt64(ByteReader& stream, size_t amount = 1u);
void SkipFloat(ByteReader& stream, size_t amount = 1u);
void SkipDouble(ByteReader& stream, size_t amount = 1u);
void SkipString(ByteReader& stream);

#endif //__I_PROTOCOL_H__
