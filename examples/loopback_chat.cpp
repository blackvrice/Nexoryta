// 세션 관리자 + 루프백 전송: 서버가 Hello 를 받아 accept 하고 Welcome 을 보낸 뒤 모두에게 방송한다.
#include <nexoryta/session/SessionManager.hpp>
#include <nexoryta/transport/LoopbackTransport.hpp>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace nexoryta;

namespace {
std::vector<std::byte> text(std::string_view s) {
    const auto* p = reinterpret_cast<const std::byte*>(s.data());
    return {p, p + s.size()};
}
std::string str(const std::vector<std::byte>& b) {
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}
} // namespace

int main() {
    LoopbackNetwork hub;
    LoopbackTransport serverTransport(hub);
    auto server = SessionManager::create(serverTransport);
    if (!server || !server->listen({"chat", 0})) {
        return 1;
    }
    struct Client {
        std::unique_ptr<LoopbackTransport> transport;
        std::optional<SessionManager> sessions;
        SessionId id;
    };
    std::vector<Client> clients(3);
    i64 now = 0;
    for (usize i = 0; i < clients.size(); ++i) {
        clients[i].transport = std::make_unique<LoopbackTransport>(hub);
        clients[i].sessions.emplace(*SessionManager::create(*clients[i].transport));
        clients[i].id = *clients[i].sessions->connect({"chat", 0}, NetworkTimestamp{now});
    }
    std::vector<SessionEvent> ev;
    for (int round = 0; round < 4; ++round) {
        now += 10'000;
        for (usize i = 0; i < clients.size(); ++i) {
            ev.clear();
            clients[i].sessions->update(NetworkTimestamp{now}, ev);
            for (auto& e : ev) {
                if (e.type == SessionEvent::Type::Opened) {
                    (void)clients[i].sessions->send(clients[i].id, legacy::kControlChannel, text("HELLO user" + std::to_string(i)));
                } else if (e.type == SessionEvent::Type::Message) {
                    std::printf("client %zu got: %s\n", i, str(e.data).c_str());
                }
            }
        }
        ev.clear();
        server->update(NetworkTimestamp{now}, ev);
        for (auto& e : ev) {
            if (e.type == SessionEvent::Type::Message && e.state == SessionState::Handshaking) {
                const std::string hello = str(e.data);
                std::printf("server: %s (session %llu)\n", hello.c_str(), static_cast<unsigned long long>(e.session.value));
                (void)server->accept(e.session);
                (void)server->send(e.session, legacy::kControlChannel, text("WELCOME"));
                server->broadcast(legacy::kBulkChannel, text(hello.substr(6) + " joined"));
            }
        }
    }
    const auto st = server->stats();
    std::printf("server: %zu active sessions\n", st.active);
    server->closeAll();
    return st.active == clients.size() ? 0 : 1;
}
