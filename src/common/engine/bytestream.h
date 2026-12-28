/*
** bytestream.h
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

#ifndef __BYTESTREAM__
#define __BYTESTREAM__

#include <vector>
#include <span>
#include <stack>
#include <map>

class ByteWriter
{
	struct ReservedType {
		size_t Pos = 0u;
		size_t Size = 0u;
	};

	const bool _bFixed = false;
	size_t _pos = 0u;
	std::vector<std::byte> _stream = {};
	std::stack<size_t> _marks = {};
	std::unordered_map<std::string, ReservedType> _reserved = {};

	void PushByte(std::byte byte);
	template<typename T>
	std::span<const T, 1u> AsSpan(const T& value) { return std::span<const T, 1u>{ std::addressof(value), 1u }; }

public:
	ByteWriter() = default;
	ByteWriter(size_t size) : _bFixed(true) { _stream.resize(size); }
	ByteWriter& Copy(const ByteWriter& from, bool full = false);
	ByteWriter& Move(ByteWriter& from, bool full = false);
	size_t Size(bool fromMark = false) const { return fromMark && !_marks.empty() ? _pos - _marks.top() : _pos; }
	size_t Capacity() const { return _stream.size(); }
	size_t Remaining() const { return IsFixedCapacity() ? Capacity() - Size() : 0u; }
	bool IsFixedCapacity() const { return _bFixed; }
	bool EndOfStream(size_t additional = 0u) const { return IsFixedCapacity() && Size() + additional >= Capacity(); }
	std::span<const std::byte> GetStream(bool fromMark = false, size_t amount = 0u) const;
	void Mark();
	void UndoMark();
	void Restore(bool keepMark = false);
	template<typename T>
	bool Reserve(const std::string& name);
	bool CopyReserve(const std::string& name, const std::string& dest, bool removeOld = false);
	void Reset();
	void Clear();
	bool WriteByte(std::byte byte);
	bool WriteBytes(std::span<const std::byte> bytes);
	template<typename T>
	bool Write(const T& value);
	template<typename T>
	bool WriteReserved(const std::string& reserved, const T& value, bool keep = false);
	template<typename T>
	bool WriteRange(std::span<const T> values);
	bool WriteString(const std::string& value);
};

template<typename T>
bool ByteWriter::Reserve(const std::string& name)
{
	if (name.empty())
		return false;
	const auto curPos = _pos;
	const auto res = std::find_if(_reserved.begin(), _reserved.end(), [&name, curPos](const auto& it) {
		return curPos == it.second.Pos || name == it.first;
	});
	if (res != _reserved.end())
		return false;
	if (!Write<T>({}))
		return false;
	_reserved[name] = { curPos, _pos - curPos };
	return true;
}

template<typename T>
bool ByteWriter::Write(const T& value)
{
	static_assert(std::is_trivially_copyable_v<T>);
	return WriteBytes(std::as_bytes(AsSpan<T>(value)));
}

template<typename T>
bool ByteWriter::WriteReserved(const std::string& reserved, const T& value, bool keep)
{
	auto posData = _reserved.find(reserved);
	if (posData == _reserved.end() || sizeof(T) != posData->second.Size)
		return false;
	const auto curPos = _pos;
	_pos = posData->second.Pos;
	const auto res = Write<T>(value);
	if (res && !keep)
		_reserved.erase(posData);
	_pos = curPos;
	return res;
}

template<typename T>
bool ByteWriter::WriteRange(std::span<const T> values)
{
	static_assert(std::is_trivially_copyable_v<T>);
	return WriteBytes(std::as_bytes(values));
}

class ByteReader
{
	size_t _pos = 0u;
	std::vector<std::byte> _stream = {};
	std::stack<size_t> _marks = {};

public:
	ByteReader() = default;
	ByteReader(std::span<const std::byte> stream) { Set(stream); }
	ByteReader& Copy(const ByteReader& from, bool full = false);
	ByteReader& Move(ByteReader& from, bool full = false);
	void Set(std::span<const std::byte> stream) { Clear(); _stream.assign(stream.begin(), stream.end()); }
	size_t Size() const { return Capacity() - Parsed(); }
	size_t Capacity() const { return _stream.size(); }
	size_t Parsed(bool fromMark = false) const { return fromMark && !_marks.empty() ? _pos - _marks.top() : _pos; }
	bool EndOfStream(size_t additional = 0u) const { return Size() <= additional; }
	std::span<const std::byte> GetStream(size_t amount = 0u, bool full = false) const;
	std::span<const std::byte> GetParsed(bool fromMark = false, size_t amount = 0u) const;
	void Mark();
	void UndoMark();
	void Restore(bool keepMark = false);
	bool SkipBytes(size_t amount);
	template<typename T>
	bool Skip(size_t amount = 1u);
	bool SkipString();
	void Reset();
	void Clear();
	bool PeekByte(std::byte& ret) const;
	std::span<const std::byte> PeekBytes(size_t amount) const;
	template<typename T>
	bool Peek(T& ret) const;
	template<typename T>
	T Peek();
	template<typename T>
	bool PeekRange(std::vector<T>& ret, size_t amount) const;
	template<typename T>
	bool PeekRange(std::span<T> ret) const;
	bool PeekString(std::string& res) const;
	bool ReadByte(std::byte& ret);
	std::span<const std::byte> ReadBytes(size_t amount);
	template<typename T>
	bool Read(T& ret);
	template<typename T>
	T Read();
	template<typename T>
	bool ReadRange(std::vector<T>& ret, size_t amount);
	template<typename T>
	bool ReadRange(std::span<T> ret);
	bool ReadString(std::string& res);

	template<typename T>
	static ByteReader Create(std::span<const T> stream) { return { std::as_bytes(stream) }; }
	template<typename T>
	void Set(std::span<const T> stream) { Set(std::as_bytes(stream)); }
};

template<typename T>
bool ByteReader::Skip(size_t amount)
{
	return SkipBytes(sizeof(T) * amount);
}

template<typename T>
bool ByteReader::Peek(T& ret) const
{
	static_assert(std::is_trivially_copyable_v<T>);

	const auto size = sizeof(T);
	auto data = PeekBytes(size);
	if (data.empty() || data.size() != size)
	{
		ret = {};
		return false;
	}
	memcpy(&ret, &data[0], size);
	return true;
}

template<typename T>
T ByteReader::Peek()
{
	T ret = {};
	Peek<T>(ret);
	return ret;
}

template<typename T>
bool ByteReader::PeekRange(std::vector<T>& ret, size_t amount) const
{
	static_assert(std::is_trivially_copyable_v<T>);

	ret.clear();
	const auto size = sizeof(T);
	const auto total = size * amount;
	auto data = PeekBytes(total);
	if (data.empty() || data.size() != total)
		return false;

	ret.resize(amount);
	for (size_t i = 0u; i < amount; ++i)
		memcpy(&ret[i], &data[i * size], size);
	return true;
}

template<typename T>
bool ByteReader::PeekRange(std::span<T> ret) const
{
	static_assert(std::is_trivially_copyable_v<T>);

	const auto size = ret.size_bytes();
	auto data = PeekBytes(size);
	if (data.empty() || data.size() != size)
		return false;
	memcpy(&ret[0], &data[0], size);
	return true;
}

template<typename T>
bool ByteReader::Read(T& ret)
{
	const auto result = Peek<T>(ret);
	if (result)
		_pos += sizeof(T);
	return result;
}

template<typename T>
T ByteReader::Read()
{
	T ret = {};
	Read<T>(ret);
	return ret;
}

template<typename T>
bool ByteReader::ReadRange(std::vector<T>& ret, size_t amount)
{
	const auto result = PeekRange<T>(ret, amount);
	if (result)
		_pos += sizeof(T) * amount;
	return result;
}

template<typename T>
bool ByteReader::ReadRange(std::span<T> ret)
{
	const auto result = PeekRange<T>(ret);
	if (result)
		_pos += ret.size_bytes();
	return result;
}

#endif
