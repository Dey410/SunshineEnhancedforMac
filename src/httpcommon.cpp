/**
 * @file src/httpcommon.cpp
 * @brief Definitions for common HTTP.
 */
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include "display_target_lease.h"
#include <optional>
#include <string>
#include <utility>

// lib includes
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/context_base.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <curl/curl.h>
#include <Simple-Web-Server/server_http.hpp>
#include <Simple-Web-Server/server_https.hpp>

// local includes
#include "config.h"
#include "crypto.h"
#include "file_handler.h"
#include "httpcommon.h"
#include "http_policy.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "process.h"
#include "rtsp.h"
#include "state_storage.h"
#include "utility.h"

namespace {
  std::once_flag curl_global_once;

  void ensure_curl_global_init() {
    std::call_once(curl_global_once, []() {
      curl_global_init(CURL_GLOBAL_DEFAULT);
      std::atexit(curl_global_cleanup);
    });
  }

  bool apply_default_ca_store(CURL *curl) {
    if (!curl) {
      return false;
    }
    (void) curl;
    return true;
  }
}  // namespace

namespace http {
  using namespace std::literals;
  namespace fs = std::filesystem;
  namespace pt = boost::property_tree;

  int reload_user_creds(const std::string &file);

  std::string unique_id;
  uuid_util::uuid_t uuid;
  bool credentials_created_this_run = false;
  net::net_e origin_web_ui_allowed;

  int init() {
    ensure_curl_global_init();
    bool clean_slate = config::sunshine.flags[config::flag::FRESH_STATE];
    origin_web_ui_allowed = net::from_enum_string(config::nvhttp.origin_web_ui_allowed);

    if (clean_slate) {
      uuid = uuid_util::uuid_t::generate();
      unique_id = uuid.string();
      auto dir = std::filesystem::temp_directory_path() / "Sunshine"sv;
      config::nvhttp.cert = (dir / ("cert-"s + unique_id)).string();
      config::nvhttp.pkey = (dir / ("pkey-"s + unique_id)).string();
    }

    const bool had_credential_material = fs::exists(config::nvhttp.pkey) || fs::exists(config::nvhttp.cert);
    if ((!fs::exists(config::nvhttp.pkey) || !fs::exists(config::nvhttp.cert))) {
      if (create_creds(config::nvhttp.pkey, config::nvhttp.cert)) {
        return -1;
      }
      credentials_created_this_run = !had_credential_material;
    }
    // Credential inspection precedes nvhttp pairing-state startup. Restore its
    // snapshot here, before malformed state could abort startup or enable setup.
    if (!clean_slate && !statefile::recover_credentials(config::sunshine.credentials_file)) {
      BOOST_LOG(error) << "Credential state and its recovery copy are unavailable; refusing credential setup.";
      return -1;
    }
    switch (user_creds_state(config::sunshine.credentials_file)) {
      case creds_state::missing_file:
        BOOST_LOG(info) << "Use the configuration API to set your new username and password before getting started";
        break;
      case creds_state::missing_fields:
        BOOST_LOG(warning) << "Credential file is missing required fields; use the configuration API to set your username and password: "
                           << config::sunshine.credentials_file;
        break;
      case creds_state::configured:
        if (reload_user_creds(config::sunshine.credentials_file)) {
          return -1;
        }
        break;
      case creds_state::unreadable:
      case creds_state::malformed:
        BOOST_LOG(error) << "Credential file cannot be used; refusing to start configuration API credential setup from "
                         << config::sunshine.credentials_file;
        return -1;
    }
    return 0;
  }

  void refresh_origin_acl() {
    origin_web_ui_allowed = net::from_enum_string(config::nvhttp.origin_web_ui_allowed);
  }

  int save_user_creds(const std::string &file, const std::string &username, const std::string &password, bool run_our_mouth) {
    pt::ptree outputTree;

    std::lock_guard<std::mutex> state_lock(statefile::state_mutex());

    if (fs::exists(file)) {
      try {
        pt::read_json(file, outputTree);
      } catch (std::exception &e) {
        BOOST_LOG(error) << "Couldn't read user credentials: "sv << e.what();
        return -1;
      }
    }

    auto salt = crypto::rand_alphabet(16);
    outputTree.put("username", username);
    outputTree.put("salt", salt);
    outputTree.put("password", util::hex(crypto::hash(password + salt)).to_string());
    try {
      statefile::write_json_atomic(file, outputTree);
    } catch (std::exception &e) {
      BOOST_LOG(error) << "error writing to the credentials file, perhaps try this again as an administrator? Details: "sv << e.what();
      return -1;
    }

    BOOST_LOG(info) << "New credentials have been created"sv;
    return 0;
  }

  creds_state user_creds_state(const std::string &file) {
    pt::ptree inputTree;
    std::lock_guard<std::mutex> state_lock(statefile::state_mutex());

    std::error_code ec;
    const bool exists = fs::exists(file, ec);
    if (ec) {
      BOOST_LOG(error) << "validating user credentials: unable to inspect "sv << file << ": "sv << ec.message();
      return creds_state::unreadable;
    }
    if (!exists) {
      return creds_state::missing_file;
    }
    if (!fs::is_regular_file(file, ec) || ec) {
      if (ec) {
        BOOST_LOG(error) << "validating user credentials: unable to inspect "sv << file << ": "sv << ec.message();
      } else {
        BOOST_LOG(error) << "validating user credentials: "sv << file << " is not a regular file"sv;
      }
      return creds_state::unreadable;
    }

    {
      std::ifstream probe(file, std::ios::binary);
      if (!probe.is_open()) {
        BOOST_LOG(error) << "validating user credentials: unable to open "sv << file;
        return creds_state::unreadable;
      }
    }

    try {
      pt::read_json(file, inputTree);
    } catch (const pt::json_parser::json_parser_error &e) {
      BOOST_LOG(error) << "validating user credentials: malformed JSON in "sv << file << ": "sv << e.what();
      return creds_state::malformed;
    } catch (std::exception &e) {
      BOOST_LOG(error) << "validating user credentials: unable to read "sv << file << ": "sv << e.what();
      return creds_state::unreadable;
    }

    if (inputTree.find("username") == inputTree.not_found() ||
        inputTree.find("password") == inputTree.not_found() ||
        inputTree.find("salt") == inputTree.not_found()) {
      return creds_state::missing_fields;
    }

    return creds_state::configured;
  }

  int reload_user_creds(const std::string &file) {
    pt::ptree inputTree;
    std::lock_guard<std::mutex> state_lock(statefile::state_mutex());
    try {
      pt::read_json(file, inputTree);
      config::sunshine.username = inputTree.get<std::string>("username");
      config::sunshine.password = inputTree.get<std::string>("password");
      config::sunshine.salt = inputTree.get<std::string>("salt");
    } catch (std::exception &e) {
      BOOST_LOG(error) << "loading user credentials: "sv << e.what();
      return -1;
    }
    return 0;
  }

  int create_creds(const std::string &pkey, const std::string &cert) {
    fs::path pkey_path = pkey;
    fs::path cert_path = cert;

    auto creds = crypto::gen_creds("Sunshine Gamestream Host"sv, 2048);
    if (creds.x509.empty() || creds.pkey.empty()) {
      BOOST_LOG(error) << "Couldn't generate host credentials"sv;
      return -1;
    }

    auto pkey_dir = pkey_path;
    auto cert_dir = cert_path;
    pkey_dir.remove_filename();
    cert_dir.remove_filename();

    std::error_code err_code {};
    fs::create_directories(pkey_dir, err_code);
    if (err_code) {
      BOOST_LOG(error) << "Couldn't create directory ["sv << pkey_dir << "] :"sv << err_code.message();
      return -1;
    }

    fs::create_directories(cert_dir, err_code);
    if (err_code) {
      BOOST_LOG(error) << "Couldn't create directory ["sv << cert_dir << "] :"sv << err_code.message();
      return -1;
    }

    // Lock down the credentials directory (LocalSystem + Administrators only) BEFORE
    // writing the private key, so the key is created under a restrictive ACL even if
    // the installer's hardening step was skipped/failed. fs::permissions below only
    // toggles the read-only attribute on Windows and does not set an ACL.
    (void) statefile::secure_private_directory(pkey_dir.string());
    if (cert_dir != pkey_dir) {
      (void) statefile::secure_private_directory(cert_dir.string());
    }

    if (file_handler::write_file(pkey.c_str(), creds.pkey)) {
      BOOST_LOG(error) << "Couldn't open ["sv << config::nvhttp.pkey << ']';
      return -1;
    }

    if (file_handler::write_file(cert.c_str(), creds.x509)) {
      BOOST_LOG(error) << "Couldn't open ["sv << config::nvhttp.cert << ']';
      return -1;
    }

    fs::permissions(pkey_path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, err_code);

    if (err_code) {
      BOOST_LOG(error) << "Couldn't change permissions of ["sv << config::nvhttp.pkey << "] :"sv << err_code.message();
      return -1;
    }

    // Keep the certificate owner-only. Only this process reads it (clients
    // receive it during pairing), and the Linux machine host refuses to start
    // when anything under its state directory is readable by other accounts.
    fs::permissions(cert_path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, err_code);

    if (err_code) {
      BOOST_LOG(error) << "Couldn't change permissions of ["sv << config::nvhttp.cert << "] :"sv << err_code.message();
      return -1;
    }

    return 0;
  }

  bool download_file(const std::string &url, const std::string &file, long ssl_version) {
    // sonar complains about weak ssl and tls versions; however sonar cannot detect the fix
    CURL *curl = curl_easy_init();  // NOSONAR
    if (!curl) {
      BOOST_LOG(error) << "Couldn't create CURL instance";
      return false;
    }

    if (std::string file_dir = file_handler::get_parent_directory(file); !file_handler::make_directory(file_dir)) {
      BOOST_LOG(error) << "Couldn't create directory ["sv << file_dir << ']';
      curl_easy_cleanup(curl);
      return false;
    }

    FILE *fp = fopen(file.c_str(), "wb");
    if (!fp) {
      BOOST_LOG(error) << "Couldn't open ["sv << file << ']';
      curl_easy_cleanup(curl);
      return false;
    }

    // Perform the download
    curl_easy_setopt(curl, CURLOPT_SSLVERSION, ssl_version);  // NOSONAR
    configure_curl_tls(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, fwrite);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp);
    curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
    CURLcode result = curl_easy_perform(curl);
    if (result != CURLE_OK) {
      BOOST_LOG(error) << "Couldn't download ["sv << url << ", code:" << result << ']';
    }
    curl_easy_cleanup(curl);
    fclose(fp);
    return result == CURLE_OK;
  }

  bool configure_curl_tls(CURL *curl) {
    if (!curl) {
      return false;
    }
    ensure_curl_global_init();
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    bool applied = apply_default_ca_store(curl);
    if (!applied) {
      BOOST_LOG(warning) << "Proceeding with libcurl default CA configuration";
    }
    return applied;
  }

  std::string url_escape(const std::string &url) {
    char *string = curl_easy_escape(nullptr, url.c_str(), static_cast<int>(url.length()));
    std::string result(string);
    curl_free(string);
    return result;
  }

  std::string url_get_host(const std::string &url) {
    CURLU *curlu = curl_url();
    curl_url_set(curlu, CURLUPART_URL, url.c_str(), static_cast<unsigned int>(url.length()));
    char *host;
    if (curl_url_get(curlu, CURLUPART_HOST, &host, 0) != CURLUE_OK) {
      curl_url_cleanup(curlu);
      return "";
    }
    std::string result(host);
    curl_free(host);
    curl_url_cleanup(curlu);
    return result;
  }

  /**
   * @brief Escape a string for safe cookie usage, percent-encoding unsafe characters.
   * @param value The raw string to escape.
   * @return The escaped string.
   */
  std::string cookie_escape(const std::string &value) {
    char *out = curl_easy_escape(nullptr, value.c_str(), static_cast<int>(value.length()));
    std::string result;
    if (out) {
      result.assign(out);
      curl_free(out);
    }
    return result;
  }

  /**
   * @brief Decode a percent-encoded cookie string.
   * @param value The escaped cookie string.
   * @return The original unescaped string.
   */
  std::string cookie_unescape(const std::string &value) {
    int outlen = 0;
    char *out = curl_easy_unescape(nullptr, value.c_str(), static_cast<int>(value.length()), &outlen);
    std::string result;
    if (out) {
      result.assign(out, outlen);
      curl_free(out);
    }
    return result;
  }

}  // namespace http
