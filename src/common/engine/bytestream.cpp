/*
** bytestream.cpp
**
** Streams for reading and writing bytes safely.
**
**---------------------------------------------------------------------------
**
** Copyright 2027 UZDoom Maintainers and Contributors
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

// HEADER FILES ------------------------------------------------------------

#include "bytestream.h"

// MACROS ------------------------------------------------------------------

// TYPES -------------------------------------------------------------------

// EXTERNAL FUNCTION PROTOTYPES --------------------------------------------

// PUBLIC FUNCTION PROTOTYPES ----------------------------------------------

// PRIVATE FUNCTION PROTOTYPES ---------------------------------------------

// EXTERNAL DATA DECLARATIONS ----------------------------------------------

// PUBLIC DATA DEFINITIONS -------------------------------------------------

// PRIVATE DATA DEFINITIONS ------------------------------------------------

// CODE --------------------------------------------------------------------

// Writer

void ByteWriter::PushByte(std::byte byte)
{
	if (Size() < Capacity())
	{
		_stream[_pos++] = byte;
	}
	else
	{
		_stream.push_back(byte);
		_pos = Capacity();
	}
}

ByteWriter& ByteWriter::Copy(const ByteWriter& from, bool full)
{
	Clear();
	_stream = from._stream;
	if (full)
	{
		_pos = from._pos;
		_marks = from._marks;
		_reserved = from._reserved;
	}
	return *this;
}

ByteWriter& ByteWriter::Move(ByteWriter& from, bool full)
{
	Clear();
	_stream = std::move(from._stream);
	if (full)
	{
		_pos = from._pos;
		_marks = std::move(from._marks);
		_reserved = std::move(from._reserved);
	}
	from.Clear();
	return *this;
}

std::span<const std::byte> ByteWriter::GetStream(bool fromMark, size_t amount) const
{
	const auto size = Size(fromMark);
	if (!size || (amount && amount > size))
		return {};
	const auto start = fromMark && !_marks.empty() ? _marks.top() : 0u;
	return { std::addressof(_stream[start]), amount ? amount : size };
}

bool ByteWriter::WriteByte(std::byte byte)
{
	if (EndOfStream())
		return false;
	PushByte(byte);
	return true;
}

bool ByteWriter::WriteBytes(std::span<const std::byte> bytes)
{
	if (bytes.empty())
		return true;
	if (EndOfStream(bytes.size() - 1u))
		return false;
	for (auto byte : bytes)
		PushByte(byte);
	return true;
}

void ByteWriter::Mark()
{
	if (_pos && (_marks.empty() || _marks.top() < _pos))
		_marks.push(_pos);
}

void ByteWriter::UndoMark()
{
	if (!_marks.empty())
		_marks.pop();
}

void ByteWriter::Restore(bool keepMark)
{
	if (!_marks.empty())
	{
		const auto oldPos = _pos;
		_pos = _marks.top();
		if (!keepMark)
			UndoMark();
		if (_pos < oldPos)
		{
			const auto newPos = _pos;
			std::erase_if(_reserved, [newPos](const auto& it) {
				const auto& value = it.second;
				return value.Pos + value.Size >= newPos;
			});
		}
	}
}

bool ByteWriter::CopyReserve(const std::string& name, const std::string& dest, bool removeOld)
{
	if (dest.empty() || name == dest)
		return false;
	const auto it = _reserved.find(name);
	if (it == _reserved.end())
		return false;
	_reserved[dest] = it->second;
	if (removeOld)
		_reserved.erase(it);
	return true;
}

void ByteWriter::Reset()
{
	_pos = 0u;
	_marks = {};
	_reserved.clear();
}

void ByteWriter::Clear()
{
	Reset();
	if (!IsFixedCapacity())
		_stream.clear();
}

bool ByteWriter::WriteString(const std::string& value)
{
	return WriteRange<char>({ value.c_str(), value.length() + 1u });
}

// Reader

ByteReader& ByteReader::Copy(const ByteReader& from, bool full)
{
	Clear();
	_stream = from._stream;
	if (full)
	{
		_pos = from._pos;
		_marks = from._marks;
	}
	return *this;
}

ByteReader& ByteReader::Move(ByteReader& from, bool full)
{
	Clear();
	_stream = std::move(from._stream);
	if (full)
	{
		_pos = from._pos;
		_marks = std::move(from._marks);
	}
	from.Clear();
	return *this;
}

std::span<const std::byte>ByteReader:: GetStream(size_t amount, bool full) const
{
	if (full)
	{
		const auto size = Capacity();
		if (!size || (amount && amount > size))
			return {};
		return { std::addressof(_stream[0u]), amount ? amount : size };
	}

	const auto size = Size();
	if (!size || (amount && amount > size))
		return {};
	return { std::addressof(_stream[_pos]), amount ? amount : size };
}

std::span<const std::byte> ByteReader::GetParsed(bool fromMark, size_t amount) const
{
	const auto size = Parsed(fromMark);
	if (!size || (amount && amount > size))
		return {};
	const auto start = fromMark && !_marks.empty() ? _marks.top() : 0u;
	return { std::addressof(_stream[start]), amount ? amount : size };
}

void ByteReader::Mark()
{
	if (_pos && (_marks.empty() || _marks.top() < _pos))
		_marks.push(_pos);
}

void ByteReader::UndoMark()
{
	if (!_marks.empty())
		_marks.pop();
}

void ByteReader::Restore(bool keepMark)
{
	if (!_marks.empty())
	{
		_pos = _marks.top();
		if (!keepMark)
			UndoMark();
	}
}

bool ByteReader::SkipBytes(size_t amount)
{
	if (!amount)
		return true;
	if (EndOfStream(amount - 1u))
		return false;
	_pos += amount;
	return true;
}

bool ByteReader::SkipString()
{
	std::string res = {};
	return ReadString(res);
}

void ByteReader::Reset()
{
	_pos = 0u;
	_marks = {};
}

void ByteReader::Clear()
{
	Reset();
	_stream.clear();
}

bool ByteReader::PeekByte(std::byte& ret) const
{
	if (EndOfStream())
		return false;
	ret = _stream[_pos];
	return true;
}

std::span<const std::byte> ByteReader::PeekBytes(size_t amount) const
{
	if (!amount || EndOfStream(amount - 1u))
		return {};
	return { std::addressof(_stream[_pos]), amount };
}

bool ByteReader::PeekString(std::string& res) const
{
	std::vector<char> str = {};
	while (!EndOfStream(str.size()))
	{
		str.push_back('\0');
		memcpy(&str.back(), &_stream[_pos + str.size() - 1u], 1u);
		if (str.back() == '\0')
			break;
	}
	// Make sure strings that didn't terminate correctly aren't read as a string either.
	if (str.empty() || str.back() != '\0')
	{
		res = "";
		return false;
	}
	res = { str.begin(), str.end() };
	return true;
}

bool ByteReader::ReadByte(std::byte& ret)
{
	if (!PeekByte(ret))
		return false;
	++_pos;
	return true;
}

std::span<const std::byte> ByteReader::ReadBytes(size_t amount)
{
	auto ret = PeekBytes(amount);
	if (!ret.empty())
		_pos += amount;
	return ret;
}

bool ByteReader::ReadString(std::string& res)
{
	const auto result = PeekString(res);
	if (result)
		_pos += res.length() + 1u;
	return result;
}
