// =======================================================================
//
// NetUdp.cpp
//
// UDP で小包を運ぶ (Windows)。待たない socket を、毎 Frame 読む。
//
// =======================================================================
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "NetSession.h"

#include <charconv>

#pragma comment(lib, "ws2_32.lib")

namespace net {
namespace {

bool StartWinsock(){
	static const bool started = []{ WSADATA data; return WSAStartup(MAKEWORD(2, 2), &data) == 0; }();
	return started;
}

sockaddr_in ToSystem(const Address& address){
	sockaddr_in out{};
	out.sin_family = AF_INET;
	out.sin_port = htons(address.port);
	out.sin_addr.s_addr = htonl(address.ip);
	return out;
}

class UdpTransport final : public ITransport {
public:
	UdpTransport(SOCKET socket, uint16_t port) : m_socket(socket), m_port(port) {}
	~UdpTransport() override { closesocket(m_socket); }

	bool Send(const Address& to, std::span<const uint8_t> packet) override {
		const sockaddr_in address = ToSystem(to);
		return sendto(m_socket, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()), 0, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) >= 0;
	}
	size_t Receive(Address& from, std::span<uint8_t> buffer) override {
		for(int i = 0; i < 64; ++i){
			sockaddr_in address{};
			int length = sizeof(address);
			const int size = recvfrom(m_socket, reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr*>(&address), &length);
			if(size > 0){
				from = { ntohl(address.sin_addr.s_addr), ntohs(address.sin_port) };
				return static_cast<size_t>(size);
			}
			// 大きすぎる物や、前に送った相手の「居ない」知らせは飛ばす。空なら終わり。
			if(size < 0 && WSAGetLastError() == WSAEWOULDBLOCK) return 0;
		}
		return 0;
	}
	uint16_t Port() const override { return m_port; }

private:
	SOCKET m_socket;
	uint16_t m_port;
};

} // namespace

std::unique_ptr<ITransport> OpenUdp(uint16_t port, const UdpOptions& options, std::string* error){
	const auto fail = [&](const char* message) -> std::unique_ptr<ITransport> {
		if(error) *error = message;
		return nullptr;
	};
	if(!StartWinsock()) return fail("The network is not available.");
	const SOCKET handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if(handle == INVALID_SOCKET) return fail("The network is not available.");
	u_long nonBlocking = 1;
	ioctlsocket(handle, FIONBIO, &nonBlocking);
	const int buffer = 1 << 20;
	setsockopt(handle, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof(buffer));
	setsockopt(handle, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buffer), sizeof(buffer));
	const BOOL exclusive = TRUE;      // 同じ Port を別のプログラムに横取りされない
	setsockopt(handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
	if(options.broadcast){
		const BOOL broadcast = TRUE;
		setsockopt(handle, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast), sizeof(broadcast));
	}
	const sockaddr_in local = ToSystem({ options.localOnly ? INADDR_LOOPBACK : INADDR_ANY, port });
	if(bind(handle, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0){
		closesocket(handle);
		return fail("The port is already in use.");
	}
	sockaddr_in bound{};
	int length = sizeof(bound);
	getsockname(handle, reinterpret_cast<sockaddr*>(&bound), &length);
	return std::make_unique<UdpTransport>(handle, ntohs(bound.sin_port));
}

std::optional<Address> ResolveAddress(const std::string& text, uint16_t defaultPort){
	Address address;
	address.port = defaultPort;
	std::string host = text;
	std::erase_if(host, [](char c){ return c == ' ' || c == '\t'; });
	if(const size_t colon = host.rfind(':'); colon != std::string::npos){
		const char* begin = host.data() + colon + 1;
		const char* end = host.data() + host.size();
		const auto [last, code] = std::from_chars(begin, end, address.port);
		if(code != std::errc() || last != end || address.port == 0) return std::nullopt;
		host.resize(colon);
	}
	if(host.empty() || !StartWinsock()) return std::nullopt;
	addrinfo hints{}, *found = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	if(getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found) return std::nullopt;
	address.ip = ntohl(reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr.s_addr);
	freeaddrinfo(found);
	return address ? std::optional(address) : std::nullopt;
}

std::vector<Address> LocalAddresses(){
	std::vector<Address> addresses;
	char name[256]{};
	if(!StartWinsock() || gethostname(name, sizeof(name) - 1) != 0) return addresses;
	addrinfo hints{}, *found = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	if(getaddrinfo(name, nullptr, &hints, &found) != 0) return addresses;
	for(const addrinfo* each = found; each; each = each->ai_next) addresses.push_back({ ntohl(reinterpret_cast<const sockaddr_in*>(each->ai_addr)->sin_addr.s_addr), 0 });
	freeaddrinfo(found);
	return addresses;
}

} // namespace net
