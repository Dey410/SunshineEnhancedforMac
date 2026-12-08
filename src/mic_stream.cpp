/**
 * @file src/mic_stream.cpp
 * @brief Definitions for receiving clients' microphones.
 */
// local includes
#include "src/mic_stream.h"

// standard includes
#include <map>
#include <span>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio.hpp>
#include <openssl/evp.h>
#include <opus/opus.h>

// local includes
#include "src/logging.h"

using namespace std::literals;

namespace mic_stream {
  namespace {
    namespace asio = boost::asio;
    using asio::ip::udp;
    using boost::system::error_code;

    /// The most samples one Opus packet decodes to: 120 ms at 48 kHz.
    constexpr std::size_t max_packet_samples = 5760;

    struct decoder_deleter_t {
      void operator()(OpusDecoder *decoder) const {
        opus_decoder_destroy(decoder);
      }
    };

    using decoder_t = std::unique_ptr<OpusDecoder, decoder_deleter_t>;

    struct cipher_deleter_t {
      void operator()(EVP_CIPHER_CTX *context) const {
        EVP_CIPHER_CTX_free(context);
      }
    };

    // A v4-mapped IPv6 address and its IPv4 address are the same client.
    std::string normalized(const asio::ip::address &address) {
      if (address.is_v6() && address.to_v6().is_v4_mapped()) {
        return asio::ip::make_address_v4(asio::ip::v4_mapped, address.to_v6()).to_string();
      }
      return address.to_string();
    }

    std::string normalized(const std::string &address) {
      error_code ec;
      const auto parsed = asio::ip::make_address(address, ec);
      return ec ? address : normalized(parsed);
    }

    // AES-128-CBC with PKCS#7 padding, as clients encrypt their microphone.
    std::optional<std::vector<std::uint8_t>> decrypt(const std::array<std::uint8_t, 16> &key, const std::array<std::uint8_t, 16> &iv, std::span<const std::uint8_t> ciphertext) {
      if (ciphertext.empty() || ciphertext.size() % 16 != 0) {
        return std::nullopt;
      }
      const std::unique_ptr<EVP_CIPHER_CTX, cipher_deleter_t> context {EVP_CIPHER_CTX_new()};
      std::vector<std::uint8_t> plaintext(ciphertext.size() + 16);
      int update = 0;
      int finished = 0;
      if (!context ||
          EVP_DecryptInit_ex(context.get(), EVP_aes_128_cbc(), nullptr, key.data(), iv.data()) != 1 ||
          EVP_DecryptUpdate(context.get(), plaintext.data(), &update, ciphertext.data(), static_cast<int>(ciphertext.size())) != 1 ||
          EVP_DecryptFinal_ex(context.get(), plaintext.data() + update, &finished) != 1) {
        return std::nullopt;
      }
      plaintext.resize(static_cast<std::size_t>(update + finished));
      return plaintext;
    }
  }  // namespace

  namespace detail {
    /// A receiver's socket and the streams registered with it, from the first registration to the last.
    struct receiver_state_t {
      /// A registered stream.
      struct client_state_t {
        client_t client;  ///< The stream.
        std::string address;  ///< The client's address, normalized.
        decoder_t decoder;  ///< The stream's Opus decoder.
        mic_stream_policy::sequencer_t sequencer;  ///< The order of the stream's packets.
        std::uint64_t played = 0;  ///< The stream's packets played.
        std::shared_ptr<std::atomic<std::int64_t>> last_played_ns;  ///< Steady-clock ns of latest decoded packet (0 = none).
      };

      receiver_state_t(mic_stream_policy::playout_t &buffer, const open_sink_t &opener):
          playout {buffer},
          open_sink {opener} {
      }

      mic_stream_policy::playout_t &playout;  ///< The receiver's playout buffer.
      const open_sink_t &open_sink;  ///< Opens the sink.
      asio::io_context io;  ///< Runs the socket's receives.
      udp::socket socket {io};  ///< The socket, open while bound.
      std::thread thread;  ///< Runs io.
      std::mutex mutex;  ///< Guards what follows.
      std::map<std::uint64_t, client_state_t> clients;  ///< The registered streams, oldest first.
      std::unique_ptr<sink_t> sink;  ///< Plays the playout buffer, once audio arrived.
      bool sink_failed = false;  ///< The sink couldn't open; not tried again until the socket reopens.
      stats_t stats;  ///< What the socket received.
      udp::endpoint peer;  ///< The sender of the datagram being received.
      std::array<std::uint8_t, 2048> buffer {};  ///< The datagram being received.
    };

    namespace {
      void handle(receiver_state_t &state, std::size_t size) {
        std::lock_guard lock {state.mutex};
        auto &stats = state.stats;
        ++stats.packets;
        const std::span<const std::uint8_t> datagram {state.buffer.data(), size};
        const auto header = mic_stream_policy::parse_header(datagram);
        if (!header) {
          ++stats.invalid;
          return;
        }
        const auto payload = datagram.subspan(mic_stream_policy::header_size);
        const auto source = normalized(state.peer.address());

        // The newest stream from the client's address that decrypts and decodes the packet takes it.
        receiver_state_t::client_state_t *owner = nullptr;
        bool known_source = false;
        std::vector<std::uint8_t> plaintext;
        std::span<const std::uint8_t> opus;
        for (auto it = state.clients.rbegin(); it != state.clients.rend() && !owner; ++it) {
          auto &candidate = it->second;
          if (candidate.address != source) {
            continue;
          }
          known_source = true;
          opus = payload;
          if (candidate.client.key) {
            auto decrypted = decrypt(*candidate.client.key, mic_stream_policy::packet_iv(candidate.client.key_id, header->sequence), payload);
            if (!decrypted) {
              continue;
            }
            plaintext = std::move(*decrypted);
            opus = plaintext;
          }
          if (opus_packet_get_nb_samples(opus.data(), static_cast<opus_int32>(opus.size()), mic_stream_policy::sample_rate) > 0) {
            owner = &candidate;
          }
        }
        if (!known_source) {
          ++stats.unknown_source;
          return;
        }
        if (!owner) {
          ++stats.undecodable;
          return;
        }

        const auto order = owner->sequencer.accept(header->sequence);
        if (!order.play) {
          ++stats.late;
          return;
        }
        std::array<float, max_packet_samples> pcm {};
        for (unsigned frame = 0; frame < order.concealed; ++frame) {
          const auto samples = opus_decode_float(owner->decoder.get(), nullptr, 0, pcm.data(), static_cast<int>(mic_stream_policy::frame_samples), 0);
          if (samples > 0) {
            state.playout.push({pcm.data(), static_cast<std::size_t>(samples)});
            ++stats.concealed;
          }
        }
        const auto samples = opus_decode_float(owner->decoder.get(), opus.data(), static_cast<opus_int32>(opus.size()), pcm.data(), static_cast<int>(pcm.size()), 0);
        if (samples <= 0) {
          ++stats.undecodable;
          return;
        }
        state.playout.push({pcm.data(), static_cast<std::size_t>(samples)});
        ++stats.played;
        ++owner->played;
        if (owner->last_played_ns) {
          owner->last_played_ns->store(
            std::chrono::steady_clock::now().time_since_epoch().count(),
            std::memory_order_relaxed
          );
        }

        if (!state.sink && !state.sink_failed) {
          state.sink = state.open_sink ? state.open_sink(state.playout) : nullptr;
          state.sink_failed = !state.sink;
          if (state.sink) {
            BOOST_LOG(info) << "Microphone: playing the microphone of the client at "sv << source;
          } else {
            BOOST_LOG(warning) << "Microphone: audio arrived from "sv << source << ", but there's nowhere to play it"sv;
          }
        }
      }

      void receive(receiver_state_t &state) {
        state.socket.async_receive_from(asio::buffer(state.buffer), state.peer, [&state](const error_code &ec, std::size_t size) {
          if (ec == asio::error::operation_aborted || !state.socket.is_open()) {
            return;
          }
          if (!ec) {
            handle(state, size);
          }
          receive(state);
        });
      }

      bool open_socket(receiver_state_t &state, const endpoint_t &endpoint) {
        error_code ec;
        const auto address = asio::ip::make_address(endpoint.address, ec);
        if (ec) {
          BOOST_LOG(error) << "Microphone: invalid bind address ["sv << endpoint.address << ']';
          return false;
        }
        state.socket.open(address.is_v6() ? udp::v6() : udp::v4(), ec);
        if (!ec && address.is_v6()) {
          state.socket.set_option(asio::ip::v6_only(false), ec);
        }
        if (!ec) {
          state.socket.bind({address, endpoint.port}, ec);
        }
        if (ec) {
          BOOST_LOG(error) << "Microphone: couldn't receive on port "sv << endpoint.port << ": "sv << ec.message();
          error_code ignored;
          state.socket.close(ignored);
          return false;
        }
        return true;
      }
    }  // namespace
  }  // namespace detail

  registration_t::~registration_t() {
    receiver_.remove(id_);
  }

  bool registration_t::is_active(const std::chrono::milliseconds window) const {
    if (!last_played_ns_) {
      return false;
    }
    const auto ts = last_played_ns_->load(std::memory_order_relaxed);
    if (ts <= 0) {
      return false;
    }
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto window_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(window).count();
    return now >= ts && (now - ts) <= window_ns;
  }

  receiver_t::receiver_t(options_t options):
      options_ {std::move(options)},
      playout_ {mic_stream_policy::sample_rate, target_delay, max_delay} {
  }

  receiver_t::~receiver_t() {
    std::lock_guard lifecycle {lifecycle_mutex_};
    if (!state_) {
      return;
    }
    state_->io.stop();
    if (state_->thread.joinable()) {
      state_->thread.join();
    }
    state_.reset();
  }

  std::unique_ptr<registration_t> receiver_t::add(client_t client) {
    std::lock_guard lifecycle {lifecycle_mutex_};
    if (!state_) {
      state_ = std::make_unique<detail::receiver_state_t>(playout_, options_.open_sink);
      const auto endpoint = options_.endpoint ? options_.endpoint() : endpoint_t {};
      if (detail::open_socket(*state_, endpoint)) {
        playout_.reset();
        BOOST_LOG(info) << "Microphone: receiving on port "sv << state_->socket.local_endpoint().port();
        detail::receive(*state_);
        state_->thread = std::thread([state = state_.get()] {
          state->io.run();
        });
      }
    }

    int opus_status = OPUS_OK;
    auto last_played_ns = std::make_shared<std::atomic<std::int64_t>>(0);
    detail::receiver_state_t::client_state_t entry {
      std::move(client),
      {},
      decoder_t {opus_decoder_create(mic_stream_policy::sample_rate, 1, &opus_status)},
      {},
      0,
      last_played_ns,
    };
    entry.address = normalized(entry.client.address);
    const auto id = ++next_id_;
    {
      std::lock_guard lock {state_->mutex};
      if (opus_status != OPUS_OK || !entry.decoder) {
        BOOST_LOG(error) << "Microphone: couldn't make an Opus decoder: "sv << opus_strerror(opus_status);
      } else {
        BOOST_LOG(debug) << "Microphone: stream "sv << entry.client.session_id << " registered for "sv << entry.address
                         << (entry.client.key ? ", encrypted"sv : ", unencrypted"sv);
        state_->clients.emplace(id, std::move(entry));
      }
    }
    return std::unique_ptr<registration_t>(new registration_t(*this, id, std::move(last_played_ns)));
  }

  void receiver_t::remove(std::uint64_t id) {
    std::lock_guard lifecycle {lifecycle_mutex_};
    if (!state_) {
      return;
    }
    {
      std::lock_guard lock {state_->mutex};
      if (const auto entry = state_->clients.find(id); entry != state_->clients.end()) {
        if (entry->second.played) {
          BOOST_LOG(info) << "Microphone: stream "sv << entry->second.client.session_id << " played "sv << entry->second.played << " packets"sv;
        }
        state_->clients.erase(entry);
      }
      if (!state_->clients.empty()) {
        return;
      }
    }

    state_->io.stop();
    if (state_->thread.joinable()) {
      state_->thread.join();
    }
    error_code ignored;
    state_->socket.close(ignored);
    // Stops playing, and moves the Mac's input back, before the buffer's next stream.
    state_->sink.reset();
    const auto &stats = state_->stats;
    if (stats.packets) {
      const auto playout = playout_.stats();
      BOOST_LOG(info) << "Microphone: closed; packets="sv << stats.packets << ", played="sv << stats.played
                      << ", concealed="sv << stats.concealed << ", late="sv << stats.late
                      << ", undecodable="sv << stats.undecodable << ", unknown source="sv << stats.unknown_source
                      << ", invalid="sv << stats.invalid << ", underruns="sv << playout.underruns
                      << ", skipped samples="sv << playout.skipped_samples << ", overflow samples="sv << playout.overflow_samples;
    }
    state_.reset();
  }

  std::uint16_t receiver_t::port() const {
    std::lock_guard lifecycle {lifecycle_mutex_};
    if (!state_ || !state_->socket.is_open()) {
      return 0;
    }
    error_code ec;
    const auto endpoint = state_->socket.local_endpoint(ec);
    return ec ? 0 : endpoint.port();
  }

  stats_t receiver_t::stats() const {
    std::lock_guard lifecycle {lifecycle_mutex_};
    if (!state_) {
      return {};
    }
    std::lock_guard lock {state_->mutex};
    return state_->stats;
  }
}  // namespace mic_stream
