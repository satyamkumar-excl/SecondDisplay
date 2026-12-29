#pragma once

#include "video_transport.hpp"

#include <poll.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>

namespace video {
// Single-session client for authenticated video. The caller owns the TCP socket.
class TlsClientTransport final : public Transport {
    GSocket* socket;
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context{SSL_CTX_new(TLS_client_method()), SSL_CTX_free};
    std::unique_ptr<SSL, decltype(&SSL_free)> session{nullptr, SSL_free};

    static void require(bool success, const char* operation) {
        if (success) return;
        const auto error = ERR_get_error();
        throw std::runtime_error(std::string(operation) +
            (error ? ": " + std::string(ERR_error_string(error, nullptr)) : ""));
    }

    template<class Operation>
    bool run(Operation operation, gint64 deadline, const char* description, gint64* wait_time = nullptr) {
        while (true) {
            const auto remaining = deadline - g_get_monotonic_time();
            if (remaining <= 0) throw std::runtime_error(std::string(description) + ": deadline exceeded");

            ERR_clear_error();
            const int result = operation();
            if (result == 1) return true;
            const int error = SSL_get_error(session.get(), result);
            if (error == SSL_ERROR_ZERO_RETURN) return false;
            if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) require(false, description);

            const auto start = g_get_monotonic_time();
            const auto time_left = deadline - start;
            if (time_left <= 0) throw std::runtime_error(std::string(description) + ": deadline exceeded");
            GError* failure = nullptr;
            const auto condition = error == SSL_ERROR_WANT_READ ? G_IO_IN : G_IO_OUT;
            const bool ready = g_socket_condition_timed_wait(socket, condition, time_left, nullptr, &failure);
            if (wait_time) *wait_time += g_get_monotonic_time() - start;
            if (!ready) {
                if (!g_error_matches(failure, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
                    throw tether::dbus_error(failure);
                g_clear_error(&failure);
                throw std::runtime_error(std::string(description) + ": deadline exceeded");
            }
        }
    }

public:
    TlsClientTransport(GSocket* connection, const char* server_cert,
                       const char* client_cert, const char* client_key) : socket(connection) {
        require(bool(context), "TLS context");
        require(SSL_CTX_set_min_proto_version(context.get(), TLS1_3_VERSION) == 1 &&
                SSL_CTX_set_max_proto_version(context.get(), TLS1_3_VERSION) == 1, "Require TLS 1.3");
        SSL_CTX_set_verify(context.get(), SSL_VERIFY_PEER, nullptr);
        SSL_CTX_set_session_cache_mode(context.get(), SSL_SESS_CACHE_OFF);
        require(SSL_CTX_load_verify_locations(context.get(), server_cert, nullptr) == 1, "Load trust");
        if (client_cert) {
            require(SSL_CTX_use_certificate_chain_file(context.get(), client_cert) == 1 &&
                    SSL_CTX_use_PrivateKey_file(context.get(), client_key, SSL_FILETYPE_PEM) == 1 &&
                    SSL_CTX_check_private_key(context.get()) == 1, "Load client identity");
        }
        session.reset(SSL_new(context.get()));
        require(bool(session) && SSL_set_fd(session.get(), g_socket_get_fd(socket)) == 1, "Attach TLS socket");

        const auto deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
        require(run([&] { return SSL_connect(session.get()); }, deadline, "TLS handshake"), "TLS handshake closed");

        std::unique_ptr<BIO, decltype(&BIO_free)> file(BIO_new_file(server_cert, "r"), BIO_free);
        require(bool(file), "Open server certificate");
        std::unique_ptr<X509, decltype(&X509_free)> expected(
            PEM_read_bio_X509(file.get(), nullptr, nullptr, nullptr), X509_free);
        std::unique_ptr<X509, decltype(&X509_free)> peer(SSL_get_peer_certificate(session.get()), X509_free);
        require(expected && peer && X509_cmp(expected.get(), peer.get()) == 0, "Unexpected TLS server certificate");

        // The server confirms it accepted the client certificate before we send any video bytes.
        char accepted = 0;
        read(&accepted, 1, deadline);
        require(accepted == 'A', "Invalid TLS admission byte");
    }

    void read(void* data, std::size_t size, gint64 deadline) override {
        auto* bytes = static_cast<char*>(data);
        while (size) {
            std::size_t received = 0;
            if (!run([&] { return SSL_read_ex(session.get(), bytes, size, &received); }, deadline, "TLS read"))
                throw std::runtime_error("Unexpected TLS EOF");
            bytes += received;
            size -= received;
        }
    }

    void write(const void* data, std::size_t size, gint64 deadline, gint64* wait_time = nullptr) override {
        std::size_t written = 0;
        if (size && !run([&] { return SSL_write_ex(session.get(), data, size, &written); },
                         deadline, "TLS write", wait_time))
            throw std::runtime_error("Unexpected TLS EOF");
    }

    void check() const override {
        // TLS control records can make the socket readable without any application data.
        pollfd event{g_socket_get_fd(socket), POLLRDHUP, 0};
        if (poll(&event, 1, 0) > 0 && (event.revents & (POLLRDHUP | POLLHUP | POLLERR | POLLNVAL)))
            throw std::runtime_error("TLS socket disconnected");
    }

    int pending_bytes() const override {
        int bytes = 0;
        return ioctl(g_socket_get_fd(socket), TIOCOUTQ, &bytes) == 0 ? bytes : -1;
    }
};
} // namespace video
