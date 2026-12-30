/*
** i_net.cpp
**
** Low-level networking code. Uses BSD sockets for UDP networking.
**
**---------------------------------------------------------------------------
**
** Copyright 1993-1996 by id Software, Inc.
** Copyright 1999-2016 Marisa Heit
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
** SPDX-License-Identifier: LicenseRef-Doom-Source-License
**
**---------------------------------------------------------------------------
**
*/

#include <stdlib.h>
#include <string.h>

/* [Petteri] Use Winsock if compiling for Win32: */
#ifdef _WIN32
#	define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#	include <windows.h>
#	include <winsock.h>
#else
#	include <arpa/inet.h>
#	include <errno.h>
#	include <netdb.h>
#	include <netinet/in.h>
#	include <sys/ioctl.h>
#	include <sys/socket.h>
#	include <unistd.h>
#	ifdef __sun
#		include <fcntl.h>
#	endif
#endif

#include "bytestream.h"
#include "c_cvars.h"
#include "cmdlib.h"
#include "engineerrors.h"
#include "i_interface.h"
#include "i_net.h"
#include "m_argv.h"
#include "m_crc32.h"
#include "m_random.h"
#include "printf.h"
#include "version.h"
#include "widgets/netstartwindow.h"
#include "filesystem.h"

/* [Petteri] Get more portable: */
#ifndef _WIN32
typedef int SOCKET;
#define SOCKET_ERROR		-1
#define INVALID_SOCKET		-1
#define closesocket			close
#define ioctlsocket			ioctl
#define Sleep(x)			usleep (x * 1000)
#define WSAEWOULDBLOCK		EWOULDBLOCK
#define WSAECONNRESET		ECONNRESET
#define WSAGetLastError()	errno
#endif

#ifndef IPPORT_USERRESERVED
#define IPPORT_USERRESERVED 5000
#endif

#ifdef _WIN32
# include "common/scripting/dap/GameEventEmit.h"
typedef int socklen_t;
const char* neterror(void);
#else
#define neterror() strerror(errno)
#endif

// TODO: Remove noverification after optfile allows properly handling unverified files.
FARG(noverification, "Multiplayer", "Allows files over netgames to be mismatched; use with caution. Can only be set by the host.", "", "");
FARG(host, "Multiplayer", "Designates the machine as the host for a multiplayer game.", "x",
	"This machine will function as a host for a multiplayer game with x players (including this"
	" machine). It will wait for other machines to connect using the -join. parameter and then"
	" start the game when everyone is connected.");
FARG(join, "Multiplayer", "Connects to a multiplayer host.", "host's IP address[:host's port]",
	 "Connect to a host for a multiplayer game.");
FARG(dup, "Multiplayer", "Send less player movement commands over the network.", "x",
	"Causes " GAMENAME " to transmit fewer player movement commands across the network. Valid"
	" values range from 1–9. For example, -dup 2 would cause " GAMENAME " to send half as many"
	" movements as normal.");
FARG(port, "Multiplayer", "Specifies an alternative IP port for a network game.", "x",
	"Specifies an alternate IP port for this machine to use during a network game. By default,"
	" port 5029 is used.");
FARG(password, "Multiplayer", "Sets a password to be able to join the lobby. Can be up to 255 characters long.", "Password123!@#",
	"");

// As per http://support.microsoft.com/kb/q192599/ the standard
// size for network buffers is 8k.
constexpr size_t MaxTransmitSize = 8000u;
constexpr size_t MinCompressionSize = 10u;
constexpr size_t MaxPasswordSize = 256u;

enum ENetConnectType : uint8_t
{
	PRE_HEARTBEAT,			// Clients are keeping each other's connections alive
	PRE_CONNECT,			// Sent from guest to host for initial connection
	PRE_CONNECT_ACK,		// Sent from host to guest to confirm they've been connected
	PRE_DISCONNECT,			// Sent from host to guest when another guest leaves
	PRE_USER_INFO,			// Clients are sending each other user infos
	PRE_USER_INFO_ACK,		// Clients are confirming sent user infos
	PRE_GAME_INFO,			// Sent from host to guest containing general game info
	PRE_GAME_INFO_ACK,		// Sent from guest to host confirming game info was gotten
	PRE_GO,					// Sent from host to guest telling them to start the game

	PRE_FULL,				// Sent from host to guest if the lobby is full
	PRE_IN_PROGRESS,		// Sent from host to guest if the game has already started
	PRE_WRONG_PASSWORD,		// Sent from host to guest if their provided password was wrong
	PRE_VERIFICATION_ERROR,	// Sent from host to guest if something failed during the verification step.
	PRE_KICKED,				// Sent from host to guest if the host kicked them from the game
	PRE_BANNED,				// Sent from host to guest if the host banned them from the game
};

enum EConnectionStatus
{
	CSTAT_NONE,			// Guest isn't connected
	CSTAT_CONNECTING,	// Guest is trying to connect
	CSTAT_WAITING,		// Guest is waiting for game info
	CSTAT_READY,		// Guest is ready to start the game
};

// These need to be synced with the window backends so information about each
// client can be properly displayed.
enum EConnectionFlags : unsigned int
{
	CFL_NONE			= 0,
	CFL_CONSOLEPLAYER	= 1,
	CFL_HOST			= 1 << 1,
};

struct FConnection
{
	EConnectionStatus Status = CSTAT_NONE;
	sockaddr_in Address = {};
	uint64_t InfoAck = 0u;
	bool bHasGameInfo = false;

	void Clear()
	{
		Status = CSTAT_NONE;
		Address = {};
		InfoAck = 0u;
		bHasGameInfo = false;
	}
};

bool netgame = false;
bool multiplayer = false;
int consoleplayer = 0;
int Net_Arbitrator = 0;
FClientStack NetworkClients = {};

uint8_t	TicDup = 1u;
int	MaxClients = 1;
int RemoteClient = -1;
ByteWriter NetWriter = {};
ByteReader NetReader = {};

static uint8_t		NetBuffer[MAX_MSGLEN] = {}; // This is only used as a form of holding information before sending it to the transmission buffer.
static FRandom		GameIDGen = {};
static uint8_t		GameID[8] = {};
static u_short		GamePort = (IPPORT_USERRESERVED + 29);
static SOCKET		MySocket = INVALID_SOCKET;
static FConnection	Connected[MAXPLAYERS] = {};
static uint8_t		TransmitBuffer[MaxTransmitSize] = {};
static TArray<sockaddr_in> BannedConnections = {};
static bool bGameStarted = false;

CUSTOM_CVAR(String, net_password, "", CVAR_IGNORE)
{
	if (strlen(self) + 1 > MaxPasswordSize)
	{
		self = "";
		Printf(TEXTCOLOR_RED "Password cannot be greater than 255 characters\n");
	}
}

// Game-specific API
void Net_SetEngineInfo(ByteWriter& stream);
FVerificationError Net_VerifyEngine(ByteReader& stream);
void Net_SetupUserInfo();
const char* Net_GetClientName(int client, unsigned int charLimit);
void Net_SetUserInfo(int client, ByteWriter& stream);
void Net_ReadUserInfo(int client, ByteReader& stream);
void Net_ReadGameInfo(ByteReader& stream);
void Net_SetGameInfo(ByteWriter& stream);

static SOCKET CreateUDPSocket()
{
	SOCKET s = socket(PF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET)
		I_FatalError("Couldn't create socket: %s", neterror());

	return s;
}

static void BindToLocalPort(SOCKET s, u_short port)
{
	sockaddr_in address = {};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = INADDR_ANY;
	address.sin_port = htons(port);

	int v = bind(s, (sockaddr *)&address, sizeof(address));
	if (v == SOCKET_ERROR)
		I_FatalError("Couldn't bind to port: %s", neterror());
}

static void BuildAddress(sockaddr_in& address, const char* addrName)
{
	FString target = {};
	u_short port = GamePort;
	const char* portName = strchr(addrName, ':');
	if (portName != nullptr)
	{
		target = FString(addrName, portName - addrName);
		u_short portConversion = atoi(portName + 1);
		if (!portConversion)
			Printf("Malformed port: %s (using %d)\n", portName + 1, GamePort);
		else
			port = portConversion;
	}
	else
	{
		target = addrName;
	}

	bool isNamed = false;
	for (size_t curChar = 0u; curChar < target.Len(); ++curChar)
	{
		char c = target[curChar];
		if ((c < '0' || c > '9') && c != '.')
		{
			isNamed = true;
			break;
		}
	}

	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	if (!isNamed)
	{
		address.sin_addr.s_addr = inet_addr(target.GetChars());
	}
	else
	{
		hostent* hostEntry = gethostbyname(target.GetChars());
		if (hostEntry == nullptr)
			I_FatalError("gethostbyname: Couldn't find %s\n%s", target.GetChars(), neterror());

		address.sin_addr.s_addr = *(int*)hostEntry->h_addr_list[0];
	}
}

int netInitCount = 0;

void StartNetworkLean()
{
	#ifdef _WIN32
	if (!DebugServer::RuntimeEvents::IsDebugServerRunning())
	{
		netInitCount++;
		if(netInitCount == 1)
		{
			WSADATA data;
			if (WSAStartup(MAKEWORD(2, 2), &data))
				I_FatalError("Couldn't initialize Windows sockets");
		}
	}
	#else
	netInitCount++;
	#endif
}

static void CloseNetworkLean()
{
	if(netInitCount == 0) return;
	netInitCount--;
	#ifdef _WIN32
	if(netInitCount == 0)
	{
		if (!DebugServer::RuntimeEvents::IsDebugServerRunning())
		{
			WSACleanup();
		}
	}
	#endif
}

bool IsNetworkStartedLean()
{
	#ifdef _WIN32
	return netInitCount > 0 || DebugServer::RuntimeEvents::IsDebugServerRunning();
	#else
	return netInitCount > 0;
	#endif
}

static void StartNetwork(bool autoPort)
{
	if(!IsNetworkStartedLean()) StartNetworkLean();

	netgame = true;
	multiplayer = true;
	MySocket = CreateUDPSocket();
	BindToLocalPort(MySocket, autoPort ? 0 : GamePort);

	u_long trueVal = 1u;
#ifndef __sun
	ioctlsocket(MySocket, FIONBIO, &trueVal);
#else
	fcntl(MySocket, F_SETFL, trueVal | O_NONBLOCK);
#endif
}

void CloseNetwork()
{
	if (MySocket != INVALID_SOCKET)
	{
		closesocket(MySocket);
		MySocket = INVALID_SOCKET;
		netgame = false;
	}

	CloseNetworkLean();
}

uint8_t GetPacketFlags(uint8_t flags)
{
	return (flags & NCMD_FLAGS);
}

ENetPacketType GetPacketType(uint8_t type)
{
	return static_cast<ENetPacketType>(type & ~NCMD_FLAGS);
}

static void GenerateGameID()
{
	const uint64_t val = GameIDGen.GenRand64();
	memcpy(GameID, &val, sizeof(val));
}

// Print a network-related message to the console. This doesn't print to the window so should
// not be used for that and is mainly for logging.
static void I_NetLog(const char* text, ...)
{
	// todo: use better abstraction once everything is migrated to in-game start screens.
#if defined _WIN32 || defined __APPLE__
	va_list ap;
	va_start(ap, text);
	VPrintf(PRINT_HIGH, text, ap);
	Printf("\n");
	va_end(ap);
#else
	FString str;
	va_list argptr;

	va_start(argptr, text);
	str.VFormat(text, argptr);
	va_end(argptr);
	fprintf(stderr, "\r%-40s\n", str.GetChars());
#endif
}

// Gracefully closes the net window so that any error messaging can be properly displayed.
static void I_NetError(const char* error)
{
	NetStartWindow::NetClose();
	I_FatalError("%s", error);
}

static void I_NetInit(const char* msg, bool host)
{
	Printf("NetLobby:: %s\n", msg);
	NetStartWindow::NetInit(msg, host);
}

// todo: later these must be dispatched by the main menu, not the start screen.
// Updates the general status of the lobby.
static void I_NetMessage(const char* msg)
{
	Printf("NetLobby:: %s\n", msg);
	NetStartWindow::NetMessage(msg);
}

// Listen for incoming connections while the lobby is active. The main thread needs to be locked up
// here to prevent the engine from continuing to start the game until everyone is ready.
static bool I_NetLoop(bool (*loopCallback)(void*), void* data)
{
	return NetStartWindow::NetLoop(loopCallback, data);
}

// A new client has just entered the game, so add them to the player list.
static void I_NetClientConnected(int client, unsigned int charLimit = 0u)
{
	Printf("NetLobby:: Client '%s' connected.\n", Net_GetClientName(client, 0u));

	const char* name = Net_GetClientName(client, charLimit);
	unsigned int flags = CFL_NONE;
	if (client == 0)
		flags |= CFL_HOST;
	if (client == consoleplayer)
		flags |= CFL_CONSOLEPLAYER;

	NetStartWindow::NetConnect(client, name, flags, Connected[client].Status);
}

// A client changed ready state.
static void I_NetClientUpdated(int client)
{
	NetStartWindow::NetUpdate(client, Connected[client].Status);
}

static void I_NetClientDisconnected(int client)
{
	Printf("NetLobby:: Client '%s' disconnected.\n", Net_GetClientName(client, 0u));
	NetStartWindow::NetDisconnect(client);
}

static void I_NetUpdatePlayers(int current, int limit)
{
	NetStartWindow::NetProgress(current, limit);
}

static bool I_ShouldStartNetGame()
{
	return NetStartWindow::ShouldStartNet();
}

static void I_GetKickClients(TArray<int>& clients)
{
	clients.Clear();

	int c = -1;
	while ((c = NetStartWindow::GetNetKickClient()) != -1)
		clients.Push(c);
}

static void I_GetBanClients(TArray<int>& clients)
{
	clients.Clear();

	int c = -1;
	while ((c = NetStartWindow::GetNetBanClient()) != -1)
		clients.Push(c);
}

void I_NetDone()
{
	NetStartWindow::NetDone();
}

void I_ClearClient(size_t client)
{
	Connected[client].Clear();
}

static int FindClient(const sockaddr_in& address)
{
	int i = 0;
	for (; i < MaxClients; ++i)
	{
		if (Connected[i].Status == CSTAT_NONE)
			continue;

		if (address.sin_addr.s_addr == Connected[i].Address.sin_addr.s_addr
			&& address.sin_port == Connected[i].Address.sin_port)
		{
			break;
		}
	}

	return i >= MaxClients ? -1 : i;
}

static void SendData(const sockaddr_in& to, std::span<const uint8_t> data)
{
	const auto size = data.size();
	if (!size)
		return;

	assert(!(data[0] & NCMD_FLAG_COMPRESSED));

	auto dataStart = &TransmitBuffer[4];
	uLong transmitSize = MaxTransmitSize - 5u;
	if (size >= MinCompressionSize)
	{
		*dataStart = data[0] | NCMD_FLAG_COMPRESSED;
		const auto res = compress2(dataStart + 1, &transmitSize, &data[1], static_cast<unsigned long>(size - 1u), 9);
		if (res != Z_OK)
			I_Error("Net compression failed (zlib error %d)", res);

		++transmitSize;
	}
	else
	{
		memcpy(dataStart, &data[0], size);
		transmitSize = static_cast<unsigned long>(size);
	}

	if (transmitSize + 4u > MaxTransmitSize)
		I_FatalError("Failed to compress data down to acceptable transmission size");

	// If a connection packet, don't check the game id since they might not have it yet.
	const uint32_t crc = GetPacketType(data[0]) == NCMD_CONNECT ? CalcCRC32(dataStart, transmitSize) : AddCRC32(CalcCRC32(dataStart, transmitSize), GameID, std::extent_v<decltype(GameID)>);
	TransmitBuffer[0] = crc >> 24;
	TransmitBuffer[1] = crc >> 16;
	TransmitBuffer[2] = crc >> 8;
	TransmitBuffer[3] = crc;

	sendto(MySocket, (const char*)TransmitBuffer, transmitSize + 4u, 0, (const sockaddr*)&to, sizeof(to));
}

static void SendPacket(const sockaddr_in& to)
{
	auto data = NetWriter.GetStream();
	if (data.size() > MAX_MSGLEN)
	{
		// Huge packets should be sent out as sequences, not as one big packet, otherwise it's prone
		// to high amounts of congestion and reordering needed.
		I_FatalError("Netbuffer overflow: Tried to send %zu bytes of data", data.size());
	}
	memcpy(NetBuffer, &data[0], data.size());
	SendData(to, { NetBuffer, data.size() });
}

static void GetPacket(sockaddr_in* const from = nullptr)
{
	sockaddr_in fromAddress;
	socklen_t fromSize = sizeof(fromAddress);

	int msgSize = recvfrom(MySocket, (char *)TransmitBuffer, MaxTransmitSize, 0,
				  (sockaddr *)&fromAddress, &fromSize);

	int client = FindClient(fromAddress);
	if (client >= 0 && msgSize == SOCKET_ERROR)
	{
		int err = WSAGetLastError();
		if (err == WSAECONNRESET)
		{
			if (consoleplayer == -1)
			{
				client = -1;
				msgSize = 0;
			}
			else
			{
				// The remote node aborted unexpectedly, so pretend it sent an exit packet. If it was the host,
				// just consider the game too bricked to continue since the host has to determine the new host properly.
				if (client == Net_Arbitrator)
					I_NetError("Host unexpectedly disconnected");

				NetBuffer[0] = NCMD_DISCONNECT;
				msgSize = 1;
			}
		}
		else if (err != WSAEWOULDBLOCK)
		{
			I_Error("Failed to get packet: %s", neterror());
		}
		else
		{
			client = -1;
			msgSize = 0;
		}
	}
	else if (msgSize >= MIN_MSGLEN)
	{
		auto dataStart = &TransmitBuffer[4];
		const auto type = GetPacketType(*dataStart);
		if (client == -1 && type != NCMD_CONNECT)
		{
			msgSize = 0;
		}
		else if (client == -1 && bGameStarted)
		{
			constexpr uint8_t Started[2] = { NCMD_CONNECT, PRE_IN_PROGRESS };
			SendData(fromAddress, Started);
			msgSize = 0;
		}
		else
		{
			const uint32_t check = type == NCMD_CONNECT ? CalcCRC32(dataStart, msgSize - 4) : AddCRC32(CalcCRC32(dataStart, msgSize - 4), GameID, std::extent_v<decltype(GameID)>);
			const uint32_t crc = (TransmitBuffer[0] << 24) | (TransmitBuffer[1] << 16) | (TransmitBuffer[2] << 8) | TransmitBuffer[3];
			if (check != crc)
			{
				DPrintf(DMSG_NOTIFY, "Checksum on packet failed: expected %u, got %u", check, crc);
				client = -1;
				msgSize = 0;
			}
			else
			{
				NetBuffer[0] = (*dataStart & ~NCMD_FLAG_COMPRESSED);
				if (GetPacketFlags(*dataStart) & NCMD_FLAG_COMPRESSED)
				{
					uLongf size = MAX_MSGLEN - 1;
					int err = uncompress(&NetBuffer[1], &size, dataStart + 1, msgSize - 5);
					if (err != Z_OK)
					{
						Printf("Net decompression failed (zlib error %s)\n", M_ZLibError(err).GetChars());
						client = -1;
						msgSize = 0;
					}
					else
					{
						msgSize = size + 1;
					}
				}
				else
				{
					msgSize -= 4;
					memcpy(&NetBuffer[1], dataStart + 1, msgSize - 1);
				}
			}
		}
	}
	else
	{
		client = -1;
		msgSize = 0;
	}

	RemoteClient = client;
	if (msgSize > 0)
		NetReader.Set<uint8_t>({ NetBuffer, (size_t)msgSize });
	else
		NetReader.Clear();
	if (from != nullptr)
		*from = fromAddress;
}

void I_NetCmd(ENetCommand cmd)
{
	if (cmd == CMD_SEND)
	{
		if (RemoteClient >= 0)
			SendPacket(Connected[RemoteClient].Address);
	}
	else if (cmd == CMD_GET)
	{
		GetPacket();
	}
}

static void SetClientAck(size_t client, size_t from, bool add)
{
	const uint64_t bit = (uint64_t)1u << from;
	if (add)
		Connected[client].InfoAck |= bit;
	else
		Connected[client].InfoAck &= ~bit;
}

static bool ClientGotAck(size_t client, size_t from)
{
	return (Connected[client].InfoAck & ((uint64_t)1u << from));
}

static bool GetConnection(sockaddr_in& from)
{
	GetPacket(&from);
	return NetReader.Size();
}

static void RejectConnection(const sockaddr_in& to, ENetConnectType reason)
{
	NetWriter.Reset();
	NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
	NetWriter.Write<ENetConnectType>(reason);
	SendPacket(to);
}

static void SendVerificationError(const sockaddr_in& to, const FVerificationError& error)
{
	NetWriter.Reset();
	NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
	NetWriter.Write<ENetConnectType>(PRE_VERIFICATION_ERROR);
	NetWriter.Write<FVerificationError::EVerifyError>(error.Error);
	if (error.Error == FVerificationError::VE_ENGINE)
	{
		NetWriter.Write<uint8_t>(error.Major);
		NetWriter.Write<uint8_t>(error.Minor);
		NetWriter.Write<uint8_t>(error.Revision);
		NetWriter.Write<uint8_t>(error.NetMajor);
		NetWriter.Write<uint8_t>(error.NetMinor);
		NetWriter.Write<uint8_t>(error.NetRevision);
	}
	else
	{
		const TArray<FString>* ar = nullptr;
		if (error.Error == FVerificationError::VE_FILE_UNKNOWN)
			ar = &error.UnknownFiles;
		else if (error.Error == FVerificationError::VE_FILE_ORDER)
			ar = &error.ExpectedOrder;
		else if (error.Error == FVerificationError::VE_FILE_MISSING)
			ar = &error.MissingFiles;

		NetWriter.Write<uint32_t>(ar->Size());
		for (auto& file : *ar)
			NetWriter.WriteString(file.GetChars());
	}

	SendPacket(to);
}

static void AddClientConnection(const sockaddr_in& from, int client)
{
	Connected[client].Status = CSTAT_CONNECTING;
	Connected[client].Address = from;
	NetworkClients += client;
	I_NetLog("Client %u joined the lobby", client);
	I_NetClientUpdated(client);

	// Make sure any ready clients are marked as needing the new client's info.
	for (int i = 1; i < MaxClients; ++i)
	{
		if (Connected[i].Status == CSTAT_READY)
		{
			Connected[i].Status = CSTAT_WAITING;
			I_NetClientUpdated(i);
		}
	}
}

static void RemoveClientConnection(int client)
{
	I_NetClientDisconnected(client);
	I_ClearClient(client);
	NetworkClients -= client;
	I_NetLog("Client %u left the lobby", client);

	// Let everyone else know the user left as well.
	NetWriter.Reset();
	NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
	NetWriter.Write<ENetConnectType>(PRE_DISCONNECT);
	NetWriter.Write<uint8_t>(client);

	for (int i = 1; i < MaxClients; ++i)
	{
		if (Connected[i].Status == CSTAT_NONE)
			continue;

		SetClientAck(i, client, false);
		for (int i = 0; i < 4; ++i)
			SendPacket(Connected[i].Address);
	}
}

void HandleIncomingConnection()
{
	if (consoleplayer != Net_Arbitrator || RemoteClient == -1)
		return;

	if (Connected[RemoteClient].Status == CSTAT_READY)
	{
		NetWriter.Reset();
		NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
		NetWriter.Write<ENetConnectType>(PRE_GO);
		SendPacket(Connected[RemoteClient].Address);
	}
}

static bool SkipFileVerification = false;
static bool Host_CheckForConnections(void* connected)
{
	const bool forceStarting = I_ShouldStartNetGame();
	const bool hasPassword = strlen(net_password) > 0;
	int* connectedPlayers = (int*)connected;

	TArray<int> toBoot = {};
	I_GetKickClients(toBoot);
	for (auto client : toBoot)
	{
		if (client <= 0 || Connected[client].Status == CSTAT_NONE)
			continue;

		sockaddr_in booted = Connected[client].Address;

		RemoveClientConnection(client);
		--*connectedPlayers;
		I_NetUpdatePlayers(*connectedPlayers, MaxClients);

		RejectConnection(booted, PRE_KICKED);
	}

	I_GetBanClients(toBoot);
	for (auto client : toBoot)
	{
		if (client <= 0 || Connected[client].Status == CSTAT_NONE)
			continue;

		sockaddr_in booted = Connected[client].Address;
		BannedConnections.Push(booted);

		RemoveClientConnection(client);
		--*connectedPlayers;
		I_NetUpdatePlayers(*connectedPlayers, MaxClients);

		RejectConnection(booted, PRE_BANNED);
	}

	sockaddr_in from;
	while (GetConnection(from))
	{
		const auto type = GetPacketType(NetReader.Read<uint8_t>());
		if (type == NCMD_DISCONNECT)
		{
			if (RemoteClient >= 0)
			{
				RemoveClientConnection(RemoteClient);
				--*connectedPlayers;
				I_NetUpdatePlayers(*connectedPlayers, MaxClients);
			}

			continue;
		}

		if (type != NCMD_CONNECT)
			continue;

		const auto connectType = NetReader.Read<ENetConnectType>();
		if (connectType == PRE_CONNECT)
		{
			if (RemoteClient >= 0)
				continue;

			std::string password = {};
			size_t banned = 0u;
			FVerificationError error = {};
			for (; banned < BannedConnections.Size(); ++banned)
			{
				if (BannedConnections[banned].sin_addr.s_addr == from.sin_addr.s_addr)
					break;
			}

			if (banned < BannedConnections.Size())
			{
				RejectConnection(from, PRE_BANNED);
			}
			else if ((error = Net_VerifyEngine(NetReader)).Error != FVerificationError::VE_NONE
					&& (error.Error == FVerificationError::VE_ENGINE || !SkipFileVerification))
			{
				SendVerificationError(from, error);
			}
			else if (*connectedPlayers >= MaxClients)
			{
				RejectConnection(from, PRE_FULL);
			}
			else if (forceStarting)
			{
				RejectConnection(from, PRE_IN_PROGRESS);
			}
			else if (hasPassword && NetReader.ReadString(password) && strcmp(net_password, password.c_str()))
			{
				RejectConnection(from, PRE_WRONG_PASSWORD);
			}
			else
			{
				int free = 1;
				for (; free < MaxClients; ++free)
				{
					if (Connected[free].Status == CSTAT_NONE)
						break;
				}

				AddClientConnection(from, free);
				++*connectedPlayers;
				I_NetUpdatePlayers(*connectedPlayers, MaxClients);
			}
		}
		else if (connectType == PRE_USER_INFO)
		{
			if (Connected[RemoteClient].Status == CSTAT_CONNECTING)
			{
				Net_ReadUserInfo(RemoteClient, NetReader);
				Connected[RemoteClient].Status = CSTAT_WAITING;
				I_NetClientConnected(RemoteClient, 16u);
			}
		}
		else if (connectType == PRE_USER_INFO_ACK)
		{
			SetClientAck(RemoteClient, NetReader.Read<uint8_t>(), true);
		}
		else if (connectType == PRE_GAME_INFO_ACK)
		{
			Connected[RemoteClient].bHasGameInfo = true;
		}
	}

	NetWriter.Reset();
	NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
	NetWriter.Mark();
	const size_t addrSize = sizeof(sockaddr_in);
	bool ready = true;
	for (int client = 1; client < MaxClients; ++client)
	{
		auto& con = Connected[client];
		// If we're starting before the lobby is full, only check against connected clients.
		if (con.Status != CSTAT_READY && (!forceStarting || con.Status != CSTAT_NONE))
			ready = false;

		if (con.Status == CSTAT_CONNECTING)
		{
			NetWriter.Write<ENetConnectType>(PRE_CONNECT_ACK);
			NetWriter.Write<uint8_t>(client);
			NetWriter.Write<uint8_t>(*connectedPlayers);
			NetWriter.Write<uint8_t>(MaxClients);
			SendPacket(con.Address);
			NetWriter.Restore(true);
		}
		else if (con.Status == CSTAT_WAITING)
		{
			bool clientReady = true;
			if (!ClientGotAck(client, client))
			{
				NetWriter.Write<ENetConnectType>(PRE_USER_INFO_ACK);
				SendPacket(con.Address);
				NetWriter.Restore(true);
				clientReady = false;
			}

			if (!con.bHasGameInfo)
			{
				NetWriter.Write<ENetConnectType>(PRE_GAME_INFO);
				NetWriter.Write<uint8_t>(TicDup);
				NetWriter.WriteRange<uint8_t>(GameID);
				Net_SetGameInfo(NetWriter);
				SendPacket(con.Address);
				NetWriter.Restore(true);
				clientReady = false;
			}

			NetWriter.Write<ENetConnectType>(PRE_USER_INFO);
			NetWriter.Mark();
			for (int i = 0; i < MaxClients; ++i)
			{
				if (i == client || Connected[i].Status == CSTAT_NONE)
					continue;

				if (!ClientGotAck(client, i))
				{
					if (Connected[i].Status >= CSTAT_WAITING)
					{
						NetWriter.Write<uint8_t>(i);
						// Client will already have the host connection information.
						if (i > 0)
							NetWriter.Write<sockaddr_in>(Connected[i].Address);
						Net_SetUserInfo(i, NetWriter);
						SendPacket(con.Address);
						NetWriter.Restore(true);
					}
					clientReady = false;
				}
			}
			NetWriter.UndoMark();
			NetWriter.Restore(true);

			if (clientReady)
			{
				con.Status = CSTAT_READY;
				I_NetClientUpdated(client);
			}
		}
		else if (con.Status == CSTAT_READY)
		{
			NetWriter.Write<ENetConnectType>(PRE_HEARTBEAT);
			NetWriter.Write<uint8_t>(*connectedPlayers);
			NetWriter.Write<uint8_t>(MaxClients);
			SendPacket(con.Address);
			NetWriter.Restore(true);
		}
	}

	return ready && (*connectedPlayers >= MaxClients || forceStarting);
}

static void SendAbort()
{
	NetWriter.Reset();
	NetWriter.Write<ENetPacketType>(NCMD_DISCONNECT);

	if (consoleplayer == 0)
	{
		for (int client = 1; client < MaxClients; ++client)
		{
			if (Connected[client].Status != CSTAT_NONE)
				SendPacket(Connected[client].Address);
		}
	}
	else
	{
		SendPacket(Connected[0].Address);
	}
}

static bool HostGame(int arg)
{
	if (arg >= Args->NumArgs() || !(MaxClients = atoi(Args->GetArg(arg))))
	{	// No player count specified, assume 2
		MaxClients = 2u;
	}

	if ((unsigned)MaxClients > MAXPLAYERS)
		I_FatalError("Cannot host a game with %u players. The limit is currently %u", MaxClients, MAXPLAYERS);

	GenerateGameID();
	NetworkClients += 0;
	Connected[consoleplayer].Status = CSTAT_READY;
	Net_SetupUserInfo();

	// If only 1 player, don't bother starting the network
	if (MaxClients == 1)
	{
		TicDup = 1u;
		multiplayer = true;
		return true;
	}

	StartNetwork(false);
	I_NetInit("Waiting for other players...", true);
	I_NetUpdatePlayers(1, MaxClients);
	I_NetClientConnected(0u, 16u);

	// Wait for the lobby to be full.
	int connectedPlayers = 1;
	// TODO: This is a really bad solution, but this will be getting removed after -optfile
	// can properly handle unverified files, so it will do for now.
	SkipFileVerification = Args->CheckParm(FArg_noverification);
	if (!I_NetLoop(Host_CheckForConnections, (void*)&connectedPlayers))
	{
		SendAbort();
		throw CExitEvent(0);
	}

	// Now go
	I_NetMessage("Starting game");
	I_NetDone();

	// If the player force started with only themselves in the lobby, start the game
	// immediately.
	if (connectedPlayers == 1)
	{
		CloseNetwork();
		MaxClients = 1;
		TicDup = 1u;
		return true;
	}

	I_NetLog("Go");

	NetWriter.Reset();
	NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
	NetWriter.Write<ENetConnectType>(PRE_GO);
	for (size_t client = 1u; client < (size_t)MaxClients; ++client)
	{
		if (Connected[client].Status != CSTAT_NONE)
			SendPacket(Connected[client].Address);
	}

	I_NetLog("Total players: %d", connectedPlayers);

	return true;
}

static FString ReadVerificationError(ByteReader& stream)
{
	const auto error = stream.Read<FVerificationError::EVerifyError>();
	if (error == FVerificationError::VE_ENGINE)
	{
		return FStringf("Engine mismatch: host expected %u.%u.%u, got %u.%u.%u",
						stream.Read<uint8_t>(), stream.Read<uint8_t>(), stream.Read<uint8_t>(),
						stream.Read<uint8_t>(), stream.Read<uint8_t>(), stream.Read<uint8_t>());
	}

	TMap<FString, FString> files = {};
	for (int i = 0; i < fileSystem.GetNumWads(); ++i)
	{
		if (!fileSystem.IsOptionalResource(i))
		{
			FString crc = fileSystem.GetResourceHash(i);
			FString name = fileSystem.GetResourceFileName(i);
			FixPathSeperator(name);
			auto a = name.Split('/', FString::TOK_SKIPEMPTY);
			files[crc] = a.Last();
		}
	}

	const size_t size = stream.Read<uint32_t>();
	if (error == FVerificationError::VE_FILE_UNKNOWN)
	{
		std::string crc = {};
		FString e = "Host found unknown files:";
		for (size_t i = 0u; i < size; ++i)
		{
			stream.ReadString(crc);
			auto file = files.CheckKey(crc);
			if (file != nullptr)
				e.AppendFormat("\n* %s", file->GetChars());
			else
				e.AppendFormat("\n* <? Unknown file ?>");
		}
		return e;
	}
	else if (error == FVerificationError::VE_FILE_ORDER)
	{
		std::string crc = {};
		FString e = "Wrong file order. Expected:";
		for (size_t i = 0u; i < size; ++i)
		{
			stream.ReadString(crc);
			auto file = files.CheckKey(crc);
			if (file != nullptr)
				e.AppendFormat("\n* %s", file->GetChars());
			else
				e.AppendFormat("\n* <? Unknown file ?>");
		}
		return e;
	}
	else if (error == FVerificationError::VE_FILE_MISSING)
	{
		std::string name = {};
		FString e = "Host was expecting missing files:";
		for (size_t i = 0u; i < size; ++i)
		{
			stream.ReadString(name);
			e.AppendFormat("\n* %s", name.c_str());
		}
		return e;
	}

	return "Unknown error";
}

static bool Guest_ContactHost(void* unused)
{
	// Listen for a reply.
	const size_t addrSize = sizeof(sockaddr_in);
	sockaddr_in from;
	while (GetConnection(from))
	{
		if (RemoteClient != 0)
			continue;

		const auto type = GetPacketType(NetReader.Read<uint8_t>());
		if (type == NCMD_DISCONNECT)
			I_NetError("The host cancelled the game");

		if (type != NCMD_CONNECT)
			continue;

		const auto connectType = NetReader.Read<ENetConnectType>();
		if (connectType == PRE_HEARTBEAT)
		{
			const int connected = NetReader.Read<uint8_t>();
			MaxClients = NetReader.Read<uint8_t>();
			I_NetUpdatePlayers(connected, MaxClients);
		}
		else if (connectType == PRE_DISCONNECT)
		{
			const int client = NetReader.Read<uint8_t>();
			I_ClearClient(client);
			NetworkClients -= client;
			SetClientAck(consoleplayer, client, false);
			I_NetClientDisconnected(client);
		}
		else if (connectType == PRE_FULL)
		{
			I_NetError("The game is full");
		}
		else if (connectType == PRE_IN_PROGRESS)
		{
			I_NetError("The game has already started");
		}
		else if (connectType == PRE_WRONG_PASSWORD)
		{
			I_NetError("Invalid password");
		}
		else if (connectType == PRE_VERIFICATION_ERROR)
		{
			I_NetError(ReadVerificationError(NetReader).GetChars());
		}
		else if (connectType == PRE_KICKED)
		{
			I_NetError("You have been kicked from the game");
		}
		else if (connectType == PRE_BANNED)
		{
			I_NetError("You have been banned from the game");
		}
		else if (connectType == PRE_CONNECT_ACK)
		{
			if (consoleplayer == -1)
			{
				NetworkClients += 0;
				Connected[0].Status = CSTAT_WAITING;
				I_NetClientUpdated(0);

				consoleplayer = NetReader.Read<uint8_t>();
				NetworkClients += consoleplayer;
				Connected[consoleplayer].Status = CSTAT_CONNECTING;
				Net_SetupUserInfo();

				const int connected = NetReader.Read<uint8_t>();
				MaxClients = NetReader.Read<uint8_t>();
				I_NetMessage("Sending game information");
				I_NetUpdatePlayers(connected, MaxClients);
				I_NetClientConnected(consoleplayer, 16u);
			}
		}
		else if (connectType == PRE_USER_INFO_ACK)
		{
			// The host will only ever send us this to confirm they've gotten our data.
			SetClientAck(consoleplayer, consoleplayer, true);
			if (Connected[consoleplayer].Status == CSTAT_CONNECTING)
			{
				Connected[consoleplayer].Status = CSTAT_WAITING;
				I_NetClientUpdated(consoleplayer);
				I_NetMessage("Waiting for game to start");
			}

			NetWriter.Reset();
			NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
			NetWriter.Write<ENetConnectType>(PRE_USER_INFO_ACK);
			NetWriter.Write<uint8_t>(consoleplayer);
			SendPacket(from);
		}
		else if (connectType == PRE_GAME_INFO)
		{
			if (!Connected[consoleplayer].bHasGameInfo)
			{
				TicDup = clamp<uint8_t>(NetReader.Read<uint8_t>(), 1u, MAXTICDUP);
				const uint64_t id = NetReader.Read<uint64_t>();
				memcpy(GameID, &id, sizeof(id));
				Net_ReadGameInfo(NetReader);
				Connected[consoleplayer].bHasGameInfo = true;
			}

			NetWriter.Reset();
			NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
			NetWriter.Write<ENetConnectType>(PRE_GAME_INFO_ACK);
			SendPacket(from);
		}
		else if (connectType == PRE_USER_INFO)
		{
			const int c = NetReader.Read<uint8_t>();
			if (!ClientGotAck(consoleplayer, c))
			{
				NetworkClients += c;
				if (c > 0)
				{
					Connected[c].Status = CSTAT_WAITING;
					NetReader.Read<sockaddr_in>(Connected[c].Address);
				}
				else
				{
					Connected[c].Status = CSTAT_READY;
				}
				Net_ReadUserInfo(c, NetReader);
				SetClientAck(consoleplayer, c, true);

				I_NetClientConnected(c, 16u);
			}

			NetWriter.Reset();
			NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
			NetWriter.Write<ENetConnectType>(PRE_USER_INFO_ACK);
			NetWriter.Write<uint8_t>(c);
			SendPacket(from);
		}
		else if (connectType == PRE_GO)
		{
			I_NetMessage("Starting game");
			I_NetLog("Received GO");
			return true;
		}
	}

	NetWriter.Reset();
	NetWriter.Write<ENetPacketType>(NCMD_CONNECT);
	if (consoleplayer == -1)
	{
		NetWriter.Write<ENetConnectType>(PRE_CONNECT);
		Net_SetEngineInfo(NetWriter);
		NetWriter.WriteString((const char*)net_password);
		SendPacket(Connected[0].Address);
	}
	else
	{
		auto& con = Connected[consoleplayer];
		if (con.Status == CSTAT_CONNECTING)
		{
			NetWriter.Write<ENetConnectType>(PRE_USER_INFO);
			Net_SetUserInfo(consoleplayer, NetWriter);
			SendPacket(Connected[0].Address);
		}
		else if (con.Status == CSTAT_WAITING)
		{
			NetWriter.Write<ENetConnectType>(PRE_HEARTBEAT);
			SendPacket(Connected[0].Address);
		}
	}

	return false;
}

static bool JoinGame(int arg)
{
	if (arg >= Args->NumArgs()
		|| Args->GetArg(arg)[0] == '-' || Args->GetArg(arg)[0] == '+')
	{
		I_FatalError("You need to specify the host machine's address");
	}

	consoleplayer = -1;
	StartNetwork(true);

	// Host is always client 0.
	BuildAddress(Connected[0].Address, Args->GetArg(arg));
	Connected[0].Status = CSTAT_CONNECTING;

	I_NetInit("Contacting host...", false);
	I_NetUpdatePlayers(0u, MaxClients);
	I_NetClientUpdated(0);

	if (!I_NetLoop(Guest_ContactHost, nullptr))
	{
		SendAbort();
		throw CExitEvent(0);
	}

	for (int i = 1u; i < MaxClients; ++i)
	{
		if (Connected[i].Status != CSTAT_NONE)
			Connected[i].Status = CSTAT_READY;
	}

	I_NetLog("Total players: %u", MaxClients);
	I_NetDone();

	return true;
}

//
// I_InitNetwork
//
bool I_InitNetwork()
{
	// set up for network
	const char* v = Args->CheckValue(FArg_dup);
	if (v != nullptr)
		TicDup = clamp<int>(atoi(v), 1, MAXTICDUP);

	v = Args->CheckValue(FArg_port);
	if (v != nullptr)
	{
		GamePort = atoi(v);
		Printf("Using alternate port %d\n", GamePort);
	}

	net_password = Args->CheckValue(FArg_password);

	// parse network game options,
	//		player 1: -host <numplayers>
	//		player x: -join <player 1's address>
	int arg = -1;
	if ((arg = Args->CheckParm(FArg_host)))
	{
		if (!HostGame(arg + 1))
			return false;
	}
	else if ((arg = Args->CheckParm(FArg_join)))
	{
		if (!JoinGame(arg + 1))
			return false;
	}
	else
	{
		// single player game
		GenerateGameID();
		TicDup = 1;
		NetworkClients += 0;
		Connected[0].Status = CSTAT_READY;
		Net_SetupUserInfo();
	}

	bGameStarted = true;
	return true;
}

#ifdef _WIN32
const char* neterror()
{
	static char neterr[16];
	int			code;

	switch (code = WSAGetLastError()) {
		case WSAEACCES:				return "EACCES";
		case WSAEADDRINUSE:			return "EADDRINUSE";
		case WSAEADDRNOTAVAIL:		return "EADDRNOTAVAIL";
		case WSAEAFNOSUPPORT:		return "EAFNOSUPPORT";
		case WSAEALREADY:			return "EALREADY";
		case WSAECONNABORTED:		return "ECONNABORTED";
		case WSAECONNREFUSED:		return "ECONNREFUSED";
		case WSAECONNRESET:			return "ECONNRESET";
		case WSAEDESTADDRREQ:		return "EDESTADDRREQ";
		case WSAEFAULT:				return "EFAULT";
		case WSAEHOSTDOWN:			return "EHOSTDOWN";
		case WSAEHOSTUNREACH:		return "EHOSTUNREACH";
		case WSAEINPROGRESS:		return "EINPROGRESS";
		case WSAEINTR:				return "EINTR";
		case WSAEINVAL:				return "EINVAL";
		case WSAEISCONN:			return "EISCONN";
		case WSAEMFILE:				return "EMFILE";
		case WSAEMSGSIZE:			return "EMSGSIZE";
		case WSAENETDOWN:			return "ENETDOWN";
		case WSAENETRESET:			return "ENETRESET";
		case WSAENETUNREACH:		return "ENETUNREACH";
		case WSAENOBUFS:			return "ENOBUFS";
		case WSAENOPROTOOPT:		return "ENOPROTOOPT";
		case WSAENOTCONN:			return "ENOTCONN";
		case WSAENOTSOCK:			return "ENOTSOCK";
		case WSAEOPNOTSUPP:			return "EOPNOTSUPP";
		case WSAEPFNOSUPPORT:		return "EPFNOSUPPORT";
		case WSAEPROCLIM:			return "EPROCLIM";
		case WSAEPROTONOSUPPORT:	return "EPROTONOSUPPORT";
		case WSAEPROTOTYPE:			return "EPROTOTYPE";
		case WSAESHUTDOWN:			return "ESHUTDOWN";
		case WSAESOCKTNOSUPPORT:	return "ESOCKTNOSUPPORT";
		case WSAETIMEDOUT:			return "ETIMEDOUT";
		case WSAEWOULDBLOCK:		return "EWOULDBLOCK";
		case WSAHOST_NOT_FOUND:		return "HOST_NOT_FOUND";
		case WSANOTINITIALISED:		return "NOTINITIALISED";
		case WSANO_DATA:			return "NO_DATA";
		case WSANO_RECOVERY:		return "NO_RECOVERY";
		case WSASYSNOTREADY:		return "SYSNOTREADY";
		case WSATRY_AGAIN:			return "TRY_AGAIN";
		case WSAVERNOTSUPPORTED:	return "VERNOTSUPPORTED";
		case WSAEDISCON:			return "EDISCON";

		default:
			mysnprintf(neterr, countof(neterr), "%d", code);
			return neterr;
	}
}
#endif
