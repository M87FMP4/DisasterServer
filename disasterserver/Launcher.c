#include "Lib.h"
#include <Server.h>
#include <Config.h>
#include <Log.h>
#include <io/Threads.h>
#include <Launcher.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#pragma comment(lib, "ws2_32.lib")
typedef SOCKET lsock_t;
#define LSOCK_INVALID INVALID_SOCKET
#define lsock_close   closesocket
#define lsock_error() WSAGetLastError()
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <unistd.h>
#include <errno.h>
typedef int lsock_t;
#define LSOCK_INVALID (-1)
#define lsock_close   close
#define lsock_error() errno
#endif

#define LAUNCHER_PACKET_SIZE 64
#define LAUNCHER_MAX_LOBBIES 10
#define LAUNCHER_MAX_PLAYERS 7

static void set_timeout(lsock_t s, int ms)
{
#ifdef _WIN32
	DWORD t = (DWORD)ms;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof(t));
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&t, sizeof(t));
#else
	struct timeval tv;
	tv.tv_sec = ms / 1000;
	tv.tv_usec = (ms % 1000) * 1000;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

static void build_reply(uint8_t* buffer)
{
	memset(buffer, 0, LAUNCHER_PACKET_SIZE);

	int count = g_config.server_count;
	if (count > LAUNCHER_MAX_LOBBIES)
		count = LAUNCHER_MAX_LOBBIES;

	buffer[0] = (uint8_t)count;
	buffer[1] = LAUNCHER_MAX_PLAYERS;

	for (int i = 0; i < count; i++)
	{
		Server* srv = disaster_get(i);
		if (!srv)
			continue;

		int players = 0;
		MutexLock(srv->state_lock);
		players = server_total(srv);
		MutexUnlock(srv->state_lock);

		buffer[2 + i * 2] = (players > 0) ? 1 : 0;
		buffer[3 + i * 2] = (uint8_t)players;
	}
}

static void answer_client(lsock_t client)
{
	uint8_t buffer[LAUNCHER_PACKET_SIZE];
	build_reply(buffer);

	int sent = 0;
	while (sent < LAUNCHER_PACKET_SIZE)
	{
		int n = send(client, (const char*)buffer + sent, LAUNCHER_PACKET_SIZE - sent, 0);
		if (n <= 0)
			break;
		sent += n;
	}
}

static lsock_t open_listener(void)
{
	lsock_t s = socket(AF_INET, SOCK_STREAM, 0);
	if (s == LSOCK_INVALID)
	{
		Info("Launcher query: socket() failed, error %d", (int)lsock_error());
		return LSOCK_INVALID;
	}

	int opt = 1;
#ifdef _WIN32
	// REUSEADDR on Windows allows second process take over same port
	setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&opt, sizeof(opt));
#else
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)g_config.port);
	addr.sin_addr.s_addr = htonl(INADDR_ANY);

	if (bind(s, (struct sockaddr*)&addr, sizeof(addr)) < 0)
	{
		Info("Launcher query: bind to TCP port %d failed, error %d", (int)g_config.port, (int)lsock_error());
		lsock_close(s);
		return LSOCK_INVALID;
	}

	if (listen(s, SOMAXCONN) < 0)
	{
		Info("Launcher query: listen() failed, error %d", (int)lsock_error());
		lsock_close(s);
		return LSOCK_INVALID;
	}

	return s;
}

void launcher_tcp_thread(Server* server)
{
#ifdef _WIN32
	WSADATA wsaData;
	if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
	{
		Info("Launcher query: WSAStartup failed");
		return;
	}
#endif

	lsock_t listener = open_listener();
	if (listener != LSOCK_INVALID)
	{
//		Info("Launcher query: listening on TCP port %d", (int)g_config.port);

		while (server->running)
		{
			fd_set readfds;
			struct timeval tv = { 1, 0 };
			FD_ZERO(&readfds);
			FD_SET(listener, &readfds);

			if (select((int)listener + 1, &readfds, NULL, NULL, &tv) <= 0)
				continue;

			lsock_t client = accept(listener, NULL, NULL);
			if (client == LSOCK_INVALID)
				continue;

			set_timeout(client, 5000);
			answer_client(client);
			lsock_close(client);
		}

		lsock_close(listener);
	}

#ifdef _WIN32
	WSACleanup();
#endif
}
