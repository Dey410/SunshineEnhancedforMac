/**
 * @file src/usb_stream_tunnel.cpp
 * @brief Definitions for VoidLink's wired streaming over usbmux.
 * @details Ported from Foundation Sunshine (AlkaidLab/foundation-sunshine, GPL-3.0); the wire
 *          format is unchanged so the same VoidLink builds work with both hosts. This port talks
 *          to usbmuxd through its Unix socket rather than Apple Mobile Device Service's TCP port.
 */
// standard includes
#include <algorithm>
#include <charconv>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

// platform includes
#include <poll.h>

// lib includes
#include <boost/asio.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <boost/system/system_error.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "src/logging.h"
#include "src/usb_stream_tunnel.h"
#include "src/utility.h"

using namespace std::literals;

namespace usb_stream_tunnel {
  namespace {
    namespace asio = boost::asio;
    namespace pt = boost::property_tree;
    using asio::ip::tcp;
    using asio::ip::udp;
    using boost::system::error_code;
    using usb_socket = asio::local::stream_protocol::socket;

    /// The most channels one offer has open at once.
    constexpr std::size_t max_channels = 32;
    /// The most iPads served at once.
    constexpr std::size_t max_devices = 8;
    /// How long a request to usbmux or a channel header may take.
    constexpr auto management_transfer_timeout = 3s;
    /// How long the video writer may wait for USB to take more data before giving up.
    constexpr auto video_transfer_stall_timeout = 120s;
    /// How long VoidLink has to start reading a video channel after it opens one.
    constexpr auto video_reader_timeout = 120s;
    /// Longest a transfer waits for its socket before it checks for a stop again.
    constexpr auto transfer_wait_slice = 50ms;
    /// Send buffer for a direct video connection. usbmuxd's socket holds 8 KB by default; this
    /// holds a whole frame, IDR frames included, so a frame goes to usbmuxd in one write.
    constexpr int video_send_buffer = 512 * 1024;

    std::mutex video_offers_mutex;
    std::unordered_map<std::string, std::weak_ptr<video_channel>> video_offers;

    // Why something failed, without the source location Boost adds to a system error.
    std::string reason(const std::exception &failure) {
      if (const auto *system = dynamic_cast<const boost::system::system_error *>(&failure)) {
        return system->code().message();
      }
      return failure.what();
    }

    bool would_block(const error_code &error) {
      return error == asio::error::would_block || error == asio::error::try_again;
    }

    // A connected UDP socket reports an earlier ICMP port-unreachable as one of these errors on
    // the next operation. That datagram is lost, but the relay stays up and waits for the
    // service to bind its port.
    bool udp_target_unreachable(const error_code &error) {
      return error == asio::error::connection_refused || error == asio::error::connection_reset;
    }

    // Waits until the socket can take or give more bytes, or until the timeout or a slice passes,
    // whichever comes first.
    void wait_until_ready(usb_socket &socket, bool writing, std::chrono::steady_clock::duration timeout) {
      pollfd entry {socket.native_handle(), static_cast<short>(writing ? POLLOUT : POLLIN), 0};
      const auto slice = std::clamp<std::chrono::steady_clock::duration>(timeout, 1ms, transfer_wait_slice);
      ::poll(&entry, 1, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(slice).count()));
    }

    // Moves bytes on a non-blocking socket, off the GameStream threads. Management traffic has a
    // short deadline; video writes allow temporary USB congestion. When the socket is full, or
    // has nothing to read, it waits for the socket rather than for a fixed time: sleeping 5 ms
    // each time usbmuxd's 8 KB buffer filled held video to about 11 Mbit/s, so frames came in
    // bursts whenever the picture moved.
    void transfer(usb_socket &socket, char *bytes, std::size_t size, bool writing, const util::stop_token &stop, const video_channel *video = nullptr) {
      const auto timeout = video ? std::chrono::steady_clock::duration {video_transfer_stall_timeout} : std::chrono::steady_clock::duration {management_transfer_timeout};
      auto deadline = std::chrono::steady_clock::now() + timeout;
      while (size) {
        if (stop.stop_requested() || (video && !video->active()) || std::chrono::steady_clock::now() >= deadline) {
          throw std::runtime_error("USB transfer stalled");
        }
        error_code error;
        const auto count = writing ? socket.write_some(asio::buffer(bytes, size), error) : socket.read_some(asio::buffer(bytes, size), error);
        if (would_block(error)) {
          wait_until_ready(socket, writing, deadline - std::chrono::steady_clock::now());
          continue;
        }
        if (error || !count) {
          throw std::runtime_error("USB connection closed");
        }
        bytes += count;
        size -= count;
        deadline = std::chrono::steady_clock::now() + timeout;
      }
    }

    std::uint32_t get_u32(const char *bytes) {
      std::uint32_t value = 0;
      for (unsigned i = 0; i < 4; ++i) {
        value |= std::uint32_t(static_cast<unsigned char>(bytes[i])) << (8 * i);
      }
      return value;
    }

    // The value after a plist dict's key.
    const pt::ptree *plist_value(const pt::ptree &dict, std::string_view name) {
      for (auto it = dict.begin(); it != dict.end(); ++it) {
        if (it->first == "key" && it->second.data() == name) {
          ++it;
          return it == dict.end() ? nullptr : &it->second;
        }
      }
      return nullptr;
    }

    usb_socket open_mux(asio::io_context &io, const std::string &path) {
      usb_socket socket {io};
      socket.connect(asio::local::stream_protocol::endpoint {path});
      socket.non_blocking(true);
      return socket;
    }

    // Sends one usbmux plist request and reads its reply, as a plist dict.
    pt::ptree mux_request(usb_socket &socket, std::string_view command, const std::string &extra, const util::stop_token &stop) {
      std::string body =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\"><dict><key>MessageType</key><string>" +
        std::string(command) +
        "</string><key>ProgName</key><string>Sunshine Enhanced</string>"
        "<key>ClientVersionString</key><string>Sunshine Enhanced</string>"
        "<key>kLibUSBMuxVersion</key><integer>3</integer>" +
        extra + "</dict></plist>";
      std::array<char, 16> header {};
      auto put = [&](unsigned offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) {
          header[offset + i] = static_cast<char>(value >> (8 * i));
        }
      };
      put(0, static_cast<std::uint32_t>(header.size() + body.size()));
      put(4, 1);  // Version 1: plist messages.
      put(8, 8);  // Type 8: plist.
      put(12, 1);  // Tag.
      transfer(socket, header.data(), header.size(), true, stop);
      transfer(socket, body.data(), body.size(), true, stop);
      transfer(socket, header.data(), header.size(), false, stop);
      const auto size = get_u32(header.data());
      const auto type = get_u32(header.data() + 8);
      if (size < header.size() || size > 256 * 1024 || get_u32(header.data() + 12) != 1) {
        throw std::runtime_error("Invalid usbmux response");
      }
      body.resize(size - header.size());
      transfer(socket, body.data(), body.size(), false, stop);
      if (type == 1 && command == "Connect"sv && body.size() == 4) {
        // A binary result, as older muxers send.
        pt::ptree response;
        response.push_back({"key", pt::ptree("Number")});
        response.push_back({"integer", pt::ptree(std::to_string(get_u32(body.data())))});
        return response;
      }
      if (type != 8) {
        throw std::runtime_error("Unexpected usbmux response type");
      }
      std::istringstream input {body};
      pt::ptree response;
      pt::read_xml(input, response, pt::xml_parser::trim_whitespace);
      return std::move(response.get_child("plist.dict"));
    }

    // Opens a byte stream to VoidLink's listener on the iPad.
    usb_socket connect_device(asio::io_context &io, const options_t &options, unsigned device, const util::stop_token &stop) {
      auto socket = open_mux(io, options.mux_path);
      // usbmux takes the port in network byte order.
      const unsigned port = ((options.device_port & 255u) << 8) | (options.device_port >> 8);
      const auto reply = mux_request(socket, "Connect", "<key>DeviceID</key><integer>" + std::to_string(device) + "</integer><key>PortNumber</key><integer>" + std::to_string(port) + "</integer>", stop);
      const auto *result = plist_value(reply, "Number");
      if (!result || result->get_value<int>(-1) != 0) {
        throw std::runtime_error("VoidLink isn't listening on the iPad");
      }
      return socket;
    }

    void send_header(usb_socket &socket, const nlohmann::json &header, const util::stop_token &stop) {
      auto text = header.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
      if (text.size() > 8192) {
        throw std::runtime_error("USB tunnel header too large");
      }
      std::array<char, 2> length {static_cast<char>(text.size() >> 8), static_cast<char>(text.size())};
      transfer(socket, length.data(), length.size(), true, stop);
      transfer(socket, text.data(), text.size(), true, stop);
    }

    // Closes both ends of a relay once either fails or the tunnel stops.
    template<typename LocalSocket>
    class relay_lifetime {
    public:
      relay_lifetime(asio::io_context &io, usb_socket &usb, LocalSocket &local, util::stop_token stop):
          timer_ {io},
          usb_ {usb},
          local_ {local},
          stop_ {std::move(stop)} {
        check_stop();
      }

      void close() {
        if (closed_) {
          return;
        }
        closed_ = true;
        error_code ignored;
        timer_.cancel();
        usb_.close(ignored);
        local_.close(ignored);
      }

    private:
      void check_stop() {
        timer_.expires_after(100ms);
        timer_.async_wait([this](error_code error) {
          if (error) {
            return;
          }
          if (stop_.stop_requested()) {
            close();
          } else {
            check_stop();
          }
        });
      }

      asio::steady_timer timer_;
      usb_socket &usb_;
      LocalSocket &local_;
      util::stop_token stop_;
      bool closed_ = false;
    };

    // Copies one direction of a TCP relay, passing on a half-close.
    template<typename Source, typename Target>
    class pump_t {
    public:
      pump_t(Source &source, Target &target, std::function<void(bool eof)> ended):
          source_ {source},
          target_ {target},
          ended_ {std::move(ended)} {
      }

      void start() {
        source_.async_read_some(asio::buffer(buffer_), [this](error_code error, std::size_t size) {
          if (error == asio::error::eof) {
            error_code ignored;
            target_.shutdown(asio::socket_base::shutdown_send, ignored);
            ended_(true);
            return;
          }
          if (error || !size) {
            ended_(false);
            return;
          }
          asio::async_write(target_, asio::buffer(buffer_.data(), size), [this](error_code error, std::size_t) {
            if (error) {
              ended_(false);
            } else {
              start();
            }
          });
        });
      }

    private:
      Source &source_;
      Target &target_;
      std::function<void(bool eof)> ended_;
      std::array<char, 64 * 1024> buffer_ {};
    };

    void relay_tcp(asio::io_context &io, usb_socket &usb, tcp::socket &local, const util::stop_token &stop) {
      relay_lifetime lifetime {io, usb, local, stop};
      unsigned ended = 0;
      const auto on_end = [&](bool eof) {
        if (!eof || ++ended == 2) {
          lifetime.close();
        }
      };
      auto to_local = std::make_unique<pump_t<usb_socket, tcp::socket>>(usb, local, on_end);
      auto to_usb = std::make_unique<pump_t<tcp::socket, usb_socket>>(local, usb, on_end);
      to_local->start();
      to_usb->start();
      io.run();
    }

    // Relays datagrams: on USB, each one follows its two-byte big-endian length.
    void relay_udp(asio::io_context &io, usb_socket &usb, udp::socket &local, const util::stop_token &stop) {
      std::array<unsigned char, 2> header {};
      auto to_local = std::make_unique<std::array<char, max_datagram>>();
      auto to_usb = std::make_unique<std::array<char, max_datagram + 2>>();
      relay_lifetime lifetime {io, usb, local, stop};
      std::function<void()> receive_usb;
      std::function<void()> receive_local;
      receive_usb = [&] {
        asio::async_read(usb, asio::buffer(header), [&](error_code error, std::size_t) {
          if (error) {
            lifetime.close();
            return;
          }
          const auto size = (std::size_t(header[0]) << 8) | header[1];
          if (size > to_local->size()) {
            lifetime.close();
            return;
          }
          asio::async_read(usb, asio::buffer(to_local->data(), size), [&, size](error_code error, std::size_t) {
            if (error) {
              lifetime.close();
              return;
            }
            local.async_send(asio::buffer(to_local->data(), size), [&](error_code error, std::size_t) {
              if (error && !udp_target_unreachable(error)) {
                lifetime.close();
              } else {
                receive_usb();
              }
            });
          });
        });
      };
      receive_local = [&] {
        local.async_receive(asio::buffer(to_usb->data() + 2, max_datagram), [&](error_code error, std::size_t size) {
          if (udp_target_unreachable(error)) {
            receive_local();
            return;
          }
          if (error) {
            lifetime.close();
            return;
          }
          (*to_usb)[0] = static_cast<char>(size >> 8);
          (*to_usb)[1] = static_cast<char>(size);
          asio::async_write(usb, asio::buffer(to_usb->data(), size + 2), [&](error_code error, std::size_t) {
            if (error) {
              lifetime.close();
            } else {
              receive_local();
            }
          });
        });
      };
      receive_usb();
      receive_local();
      io.run();
    }

    // Serves one direct video channel: publishes its token, waits for VoidLink to start reading,
    // then writes what the stream queues.
    void run_video(const util::stop_token &stop, const options_t &options, unsigned device, const std::string &session, std::uint32_t id) {
      asio::io_context io;
      auto usb = connect_device(io, options, device, stop);
      // If macOS refuses, writes still go through, 8 KB at a time.
      error_code ignored;
      usb.set_option(asio::socket_base::send_buffer_size(video_send_buffer), ignored);
      auto channel = std::make_shared<video_channel>();
      const auto token = options.make_id();
      if (!offer_video(token, channel)) {
        return;
      }
      try {
        send_header(usb, {{"type", "video"}, {"session", session}, {"id", id}, {"token", token}}, stop);
        const auto expires = std::chrono::steady_clock::now() + video_reader_timeout;
        // VoidLink sends one 'V' once its receive thread is ready.
        while (!stop.stop_requested() && channel->active() && std::chrono::steady_clock::now() < expires) {
          char start = 0;
          error_code error;
          const auto count = usb.read_some(asio::buffer(&start, 1), error);
          if (would_block(error)) {
            std::this_thread::sleep_for(5ms);
            continue;
          }
          if (error || count != 1 || start != 'V' || !channel->claimed.load()) {
            break;
          }
          channel->reader_started();
          std::vector<char> batch;
          while (!stop.stop_requested() && channel->active()) {
            if (channel->next_batch(batch)) {
              const auto bytes = batch.size();
              transfer(usb, batch.data(), bytes, true, stop, channel.get());
              channel->complete_batch(bytes);
            } else {
              // VoidLink sends nothing more, so anything readable means it closed the channel.
              char byte = 0;
              usb.receive(asio::buffer(&byte, 1), asio::socket_base::message_peek, error);
              if (!would_block(error)) {
                break;
              }
            }
          }
          break;
        }
      } catch (const std::exception &error) {
        BOOST_LOG(debug) << "VoidLink USB: video channel "sv << id << " on device "sv << device << " ended: "sv << reason(error);
      }
      channel->close();
      withdraw_video(token);
    }

    // Relays one GameStream port over one USB connection.
    void run_channel(const util::stop_token &stop, const options_t &options, unsigned device, const std::string &session, std::uint32_t channel, unsigned service, const asio::ip::address &local) {
      asio::io_context io;
      const nlohmann::json header {{"type", "channel"}, {"session", session}, {"id", channel}};
      if (service < 3) {
        tcp::socket endpoint {io};
        endpoint.connect({local, options.ports[service]});
        endpoint.set_option(tcp::no_delay(true));
        auto usb = connect_device(io, options, device, stop);
        send_header(usb, header, stop);
        relay_tcp(io, usb, endpoint, stop);
      } else {
        udp::socket endpoint {io};
        endpoint.connect({local, options.ports[service]});
        auto usb = connect_device(io, options, device, stop);
        send_header(usb, header, stop);
        relay_udp(io, usb, endpoint, stop);
      }
    }

    // A thread that records when its work ends, so the owner can reap it.
    struct worker_t {
      std::shared_ptr<std::atomic_bool> done;
      util::jthread thread;

      template<typename Work>
      explicit worker_t(Work work):
          worker_t(std::make_shared<std::atomic_bool>(false), std::move(work)) {
      }

    private:
      template<typename Work>
      worker_t(std::shared_ptr<std::atomic_bool> completion, Work work):
          done {completion},
          thread {[completion = std::move(completion), work = std::move(work)](util::stop_token stop) {
            try {
              work(stop);
            } catch (const std::exception &error) {
              BOOST_LOG(debug) << "VoidLink USB: channel ended: "sv << reason(error);
            }
            completion->store(true);
          }} {
      }
    };

    // Offers this host to one iPad and opens the channels VoidLink asks for, until the iPad
    // closes the offer or sends a malformed command.
    void run_device(const util::stop_token &stop, const options_t &options, unsigned device, const asio::ip::address &local) {
      asio::io_context io;
      auto control = connect_device(io, options, device, stop);
      const auto session = options.make_id();
      send_header(control, {{"type", "offer"}, {"session", session}, {"hostId", options.host_id}, {"hostName", options.host_name}, {"ports", options.ports}, {"directVideo", true}}, stop);
      BOOST_LOG(info) << "VoidLink USB: offered this host to the iPad on USB (device "sv << device << ')';
      auto closed_log = util::fail_guard([device]() {
        BOOST_LOG(info) << "VoidLink USB: the offer to device "sv << device << " ended"sv;
      });

      std::unordered_map<std::uint32_t, worker_t> channels;
      std::string commands;
      std::array<char, 1024> buffer {};
      error_code read_error;
      std::size_t count = 0;
      bool completed = false;
      auto read_command = [&] {
        completed = false;
        control.async_read_some(asio::buffer(buffer), [&](error_code error, std::size_t size) {
          read_error = error;
          count = size;
          completed = true;
        });
      };
      read_command();
      while (!stop.stop_requested()) {
        io.run_for(100ms);
        io.restart();
        std::erase_if(channels, [](const auto &entry) {
          return entry.second.done->load();
        });
        if (!completed) {
          continue;
        }
        if (read_error || !count) {
          break;
        }
        commands.append(buffer.data(), count);
        for (std::size_t newline; (newline = commands.find('\n')) != std::string::npos;) {
          const auto command = parse_open(std::string_view {commands}.substr(0, newline));
          commands.erase(0, newline + 1);
          if (!command) {
            BOOST_LOG(warning) << "VoidLink USB: device "sv << device << " sent a malformed command; ending its offer"sv;
            return;
          }
          if (channels.size() >= max_channels || channels.contains(command->id)) {
            BOOST_LOG(debug) << "VoidLink USB: ignoring OPEN "sv << command->id << " service "sv << command->service << " on device "sv << device
                             << (channels.contains(command->id) ? ": duplicate channel id"sv : ": channel limit reached"sv);
            continue;
          }
          channels.try_emplace(command->id, [&options, device, session, local, command = *command](util::stop_token channel_stop) {
            if (command.service == direct_video_service) {
              run_video(channel_stop, options, device, session, command.id);
            } else {
              run_channel(channel_stop, options, device, session, command.id, command.service, local);
            }
          });
        }
        if (commands.size() > 32) {
          break;
        }
        read_command();
      }
    }
  }  // namespace

  bool video_channel::enqueue(std::vector<char> batch) {
    std::lock_guard lock {mutex_};
    if (closed_ || batch.empty()) {
      return false;
    }
    if (batch.size() > max_queue_bytes - std::min(max_queue_bytes, queued_bytes_ + in_flight_bytes_)) {
      queue_.clear();
      queued_bytes_ = 0;
      ready_.notify_one();
      return false;
    }
    queued_bytes_ += batch.size();
    queue_.push_back(std::move(batch));
    ready_.notify_one();
    return true;
  }

  bool video_channel::next_batch(std::vector<char> &batch) {
    std::unique_lock lock {mutex_};
    ready_.wait_for(lock, 100ms, [&] {
      return closed_ || !queue_.empty();
    });
    if (closed_ || queue_.empty()) {
      return false;
    }
    batch = std::move(queue_.front());
    queued_bytes_ -= batch.size();
    in_flight_bytes_ += batch.size();
    queue_.pop_front();
    return true;
  }

  void video_channel::complete_batch(std::size_t bytes) {
    std::lock_guard lock {mutex_};
    in_flight_bytes_ = bytes >= in_flight_bytes_ ? 0 : in_flight_bytes_ - bytes;
    ready_.notify_one();
  }

  bool video_channel::active() const {
    std::lock_guard lock {mutex_};
    return !closed_;
  }

  bool video_channel::wait_for_reader(std::chrono::milliseconds timeout) {
    std::unique_lock lock {mutex_};
    ready_.wait_for(lock, timeout, [&] {
      return closed_ || reader_started_;
    });
    return reader_started_ && !closed_;
  }

  void video_channel::reader_started() {
    std::lock_guard lock {mutex_};
    reader_started_ = true;
    ready_.notify_all();
  }

  void video_channel::close() {
    std::lock_guard lock {mutex_};
    closed_ = true;
    queue_.clear();
    queued_bytes_ = 0;
    in_flight_bytes_ = 0;
    ready_.notify_all();
  }

  std::shared_ptr<video_channel> claim_video(std::string_view token) {
    if (token.size() != 36) {
      return {};
    }
    std::lock_guard lock {video_offers_mutex};
    auto entry = video_offers.find(std::string(token));
    if (entry == video_offers.end()) {
      return {};
    }
    auto channel = entry->second.lock();
    video_offers.erase(entry);
    if (!channel || !channel->active()) {
      return {};
    }
    channel->claimed.store(true);
    return channel;
  }

  bool offer_video(const std::string &token, const std::shared_ptr<video_channel> &channel) {
    std::lock_guard lock {video_offers_mutex};
    return video_offers.emplace(token, channel).second;
  }

  void withdraw_video(const std::string &token) {
    std::lock_guard lock {video_offers_mutex};
    video_offers.erase(token);
  }

  bool append_video_datagram(std::vector<char> &batch, std::string_view prefix, std::string_view payload) {
    if (payload.empty() || payload.size() > max_datagram || prefix.size() > max_datagram - payload.size()) {
      return false;
    }
    const auto size = prefix.size() + payload.size();
    batch.push_back(static_cast<char>(size >> 8));
    batch.push_back(static_cast<char>(size));
    batch.insert(batch.end(), prefix.begin(), prefix.end());
    batch.insert(batch.end(), payload.begin(), payload.end());
    return true;
  }

  video_gate_e gate_video_frame(bool channel_active, std::atomic_bool &waiting_idr, bool frame_is_idr) {
    if (!channel_active) {
      return video_gate_e::stop;
    }
    if (frame_is_idr) {
      waiting_idr.store(false, std::memory_order_release);
      return video_gate_e::send;
    }
    return waiting_idr.load(std::memory_order_acquire) ? video_gate_e::drop : video_gate_e::send;
  }

  bool announce_accepts_video(bool channel_active, std::optional<std::string_view> announced_version, int packet_size) {
    // Each datagram is a packet plus at most a 32-byte encryption prefix, after a two-byte length.
    constexpr int max_packet_size = 65000;
    return channel_active && announced_version && *announced_version == "1"sv && packet_size > 0 && packet_size <= max_packet_size;
  }

  std::optional<open_command_t> parse_open(std::string_view line) {
    constexpr auto verb = "OPEN "sv;
    if (!line.starts_with(verb) || line.size() > 32) {
      return std::nullopt;
    }
    open_command_t command;
    const auto *const end = line.data() + line.size();
    const auto id_result = std::from_chars(line.data() + verb.size(), end, command.id);
    if (id_result.ec != std::errc {} || command.id == 0 || id_result.ptr == end || *id_result.ptr != ' ') {
      return std::nullopt;
    }
    const auto service_result = std::from_chars(id_result.ptr + 1, end, command.service);
    if (service_result.ec != std::errc {} || service_result.ptr != end || command.service > direct_video_service) {
      return std::nullopt;
    }
    return command;
  }

  std::string loopback_target(std::string_view bind_address) {
    if (bind_address.empty() || bind_address == "0.0.0.0"sv) {
      return "127.0.0.1";
    }
    if (bind_address == "::"sv) {
      return "::1";
    }
    return std::string(bind_address);
  }

  void run(util::stop_token stop, options_t options) {
    error_code address_error;
    const auto local = asio::ip::make_address(options.local_address, address_error);
    if (address_error || local.is_unspecified() || local.is_multicast()) {
      BOOST_LOG(error) << "VoidLink USB streaming can't start: invalid local address ["sv << options.local_address << ']';
      return;
    }
    if (!options.make_id) {
      BOOST_LOG(error) << "VoidLink USB streaming can't start: no way to make session IDs"sv;
      return;
    }
    BOOST_LOG(info) << "VoidLink USB streaming enabled: looking for iPads through "sv << options.mux_path;
    std::unordered_map<unsigned, worker_t> devices;
    std::string discovery_error;
    while (!stop.stop_requested()) {
      std::erase_if(devices, [](const auto &entry) {
        return entry.second.done->load();
      });
      try {
        asio::io_context io;
        auto socket = open_mux(io, options.mux_path);
        const auto response = mux_request(socket, "ListDevices", {}, stop);
        if (const auto *list = plist_value(response, "DeviceList")) {
          for (const auto &[type, device] : *list) {
            if (stop.stop_requested() || devices.size() >= max_devices) {
              break;
            }
            if (type != "dict") {
              continue;
            }
            const auto *props = plist_value(device, "Properties");
            const auto *connection = props ? plist_value(*props, "ConnectionType") : nullptr;
            const auto *id_field = plist_value(device, "DeviceID");
            const auto id = id_field ? id_field->get_value<unsigned>(0) : 0;
            if (!id || !connection || connection->data() != "USB" || devices.contains(id)) {
              continue;
            }
            devices.try_emplace(id, [&options, id, local](util::stop_token device_stop) {
              run_device(device_stop, options, id, local);
            });
          }
        }
        if (!discovery_error.empty()) {
          BOOST_LOG(info) << "VoidLink USB: usbmux is available again"sv;
          discovery_error.clear();
        }
      } catch (const std::exception &failure) {
        if (stop.stop_requested()) {
          break;
        }
        // Report each distinct reason once, for example while usbmuxd isn't running.
        if (const auto why = reason(failure); discovery_error != why) {
          discovery_error = why;
          BOOST_LOG(warning) << "VoidLink USB: can't reach usbmux: "sv << discovery_error;
        }
      }
      const auto wake = std::chrono::steady_clock::now() + options.discovery_interval;
      while (!stop.stop_requested() && std::chrono::steady_clock::now() < wake) {
        std::this_thread::sleep_for(std::min<std::chrono::steady_clock::duration>(50ms, wake - std::chrono::steady_clock::now()));
      }
    }
  }
}  // namespace usb_stream_tunnel
