#pragma once
// 테스트 도우미 — 문자열 ↔ 바이트, 조건이 될 때까지 transport 를 돌리기.
#include <chrono>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace nexoryta::test {

inline std::vector<std::byte> bytesOf(std::string_view s) {
    std::vector<std::byte> out(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<std::byte>(s[i]);
    }
    return out;
}

inline std::string textOf(std::span<const std::byte> b) {
    std::string s(b.size(), '\0');
    for (std::size_t i = 0; i < b.size(); ++i) {
        s[i] = static_cast<char>(b[i]);
    }
    return s;
}

// 소멸할 때 join 하는 스레드. std::jthread 는 Apple libc++ (Xcode 16) 에 없다
class JoiningThread {
public:
    template <class F>
    explicit JoiningThread(F&& f) : m_thread(std::forward<F>(f)) {}
    ~JoiningThread() {
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
    JoiningThread(const JoiningThread&) = delete;
    JoiningThread& operator=(const JoiningThread&) = delete;

private:
    std::thread m_thread;
};

// pred 가 참이 될 때까지 step 을 부른다 (실제 시간 상한). 참이 되면 true
inline bool spinUntil(const std::function<bool()>& pred, const std::function<void()>& step,
                      std::chrono::milliseconds limit = std::chrono::milliseconds(5000)) {
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline) {
        step();
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pred();
}

// 이 개발 기계 (Windows 11) 에서는 새로 bind 한 소켓으로 가는 첫 데이터그램이 버려진다 — 순수 Python 소켓으로도 재현되는
// 호스트 필터의 동작이다 (docs/DEVELOPMENT_LOG.md). UDP 는 원래 신뢰할 수 없으므로 시험은 받을 수 있을 때까지 다시 보낸다.
// send 가 실패하면 즉시 false. readable 은 짧게 (100 ms 쯤) 기다리는 함수.
inline bool sendUntilReadable(const std::function<bool()>& send, const std::function<bool()>& readable, int tries = 30) {
    for (int i = 0; i < tries; ++i) {
        if (!send()) {
            return false;
        }
        if (readable()) {
            return true;
        }
    }
    return false;
}

} // namespace nexoryta::test
