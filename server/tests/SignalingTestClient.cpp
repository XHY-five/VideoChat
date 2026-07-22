// 信令服务器自动化测试客户端(同步阻塞实现,仅用于测试,非生产代码)
//
// 测试场景:模拟 Alice 与 Bob 两个用户的完整信令流程 ——
//   1. Alice 加入房间 1001,收到 joined(成员列表为空)
//   2. Bob 加入同一房间,收到 joined(成员列表含 Alice);Alice 收到 user-joined 广播
//   3. Alice -> Bob 发送 SDP Offer,验证 Bob 收到且服务器注入了 from 字段
//   4. Bob -> Alice 回 SDP Answer
//   5. Bob -> Alice 发送 ICE Candidate
//   6. Bob 离开房间,验证 Alice 收到 user-left 广播
//
// 用法:先启动 signaling_server,再运行本程序:signaling_test_client [host] [port]
#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/json.hpp>

#include <iostream>
#include <string>

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace json = boost::json;
using boost::asio::ip::tcp;

namespace {

int failCount = 0;

void expect(bool bCondition, const std::string& what) {
    if (bCondition) {
        std::cout << "  [PASS] " << what << '\n';
    } else {
        std::cout << "  [FAIL] " << what << '\n';
        ++failCount;
    }
}

// 一个同步 WebSocket 测试连接:发 JSON、收 JSON
class TestClient {
public:
    TestClient(boost::asio::io_context& ioContext, const std::string& host, const std::string& port)
        : m_ws(ioContext) {
        tcp::resolver resolver{ioContext};
        const auto endpoints = resolver.resolve(host, port);
        boost::asio::connect(m_ws.next_layer().socket(), endpoints);
        m_ws.handshake(host, "/");
    }

    void send(const json::object& msg) { m_ws.write(boost::asio::buffer(json::serialize(msg))); }

    json::object read() {
        beast::flat_buffer buffer;
        m_ws.read(buffer);
        return json::parse(beast::buffers_to_string(buffer.data())).as_object();
    }

    void close() { m_ws.close(websocket::close_code::normal); }

private:
    websocket::stream<beast::tcp_stream> m_ws;
};

std::string asString(const json::object& obj, const char* key) {
    const auto* pValue = obj.if_contains(key);
    return (pValue && pValue->is_string()) ? std::string{pValue->as_string()} : std::string{};
}

}  // namespace

int main(int argc, char* argv[]) {
    const std::string host = (argc > 1) ? argv[1] : "127.0.0.1";
    const std::string port = (argc > 2) ? argv[2] : "9000";
    try {
        boost::asio::io_context ioContext;

        std::cout << "== 1. Alice joins room 1001 ==\n";
        TestClient alice{ioContext, host, port};
        alice.send({{"type", "join"}, {"roomId", "1001"}, {"userId", "alice"}, {"nickname", "Alice"}});
        auto msg = alice.read();
        expect(asString(msg, "type") == "joined", "alice receives joined");
        expect(msg.at("members").as_array().empty(), "room is empty before bob joins");

        std::cout << "== 2. Bob joins the same room ==\n";
        TestClient bob{ioContext, host, port};
        bob.send({{"type", "join"}, {"roomId", "1001"}, {"userId", "bob"}, {"nickname", "Bob"}});
        msg = bob.read();
        expect(asString(msg, "type") == "joined", "bob receives joined");
        const auto& members = msg.at("members").as_array();
        expect(members.size() == 1 && asString(members.at(0).as_object(), "userId") == "alice",
               "bob sees alice in member list");
        msg = alice.read();
        expect(asString(msg, "type") == "user-joined" && asString(msg, "userId") == "bob",
               "alice receives user-joined broadcast for bob");

        std::cout << "== 3. Alice sends SDP Offer to Bob ==\n";
        alice.send({{"type", "offer"}, {"to", "bob"}, {"sdp", "fake-offer-sdp"}});
        msg = bob.read();
        expect(asString(msg, "type") == "offer" && asString(msg, "sdp") == "fake-offer-sdp",
               "bob receives the offer");
        expect(asString(msg, "from") == "alice", "server injected from=alice");

        std::cout << "== 4. Bob replies with SDP Answer ==\n";
        bob.send({{"type", "answer"}, {"to", "alice"}, {"sdp", "fake-answer-sdp"}});
        msg = alice.read();
        expect(asString(msg, "type") == "answer" && asString(msg, "from") == "bob",
               "alice receives the answer from bob");

        std::cout << "== 5. Bob sends ICE Candidate to Alice ==\n";
        bob.send({{"type", "candidate"},
                  {"to", "alice"},
                  {"candidate", "candidate:0 1 UDP 2122252543 192.168.1.2 50000 typ host"},
                  {"sdpMid", "0"},
                  {"sdpMLineIndex", 0}});
        msg = alice.read();
        expect(asString(msg, "type") == "candidate" && asString(msg, "from") == "bob",
               "alice receives the candidate from bob");

        std::cout << "== 6. Bob leaves, Alice gets user-left ==\n";
        bob.send({{"type", "leave"}});
        msg = alice.read();
        expect(asString(msg, "type") == "user-left" && asString(msg, "userId") == "bob",
               "alice receives user-left broadcast for bob");

        bob.close();
        alice.close();
    } catch (const std::exception& e) {
        std::cerr << "[test] exception: " << e.what() << '\n';
        return 1;
    }

    std::cout << (failCount == 0 ? "\nALL TESTS PASSED\n" : "\nTESTS FAILED\n");
    return failCount == 0 ? 0 : 1;
}
