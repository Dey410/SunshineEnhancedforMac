/**
 * @file src/platform/linux/maintenance_cli.h
 * @brief Native-package maintenance commands, dispatched before host startup.
 */
#pragma once

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

#include <unistd.h>

namespace platf::linux_cli {
  inline constexpr const char *help =
    "Linux maintenance (native packages):\n"
    "  vibeshine paths                    Show settings and program locations\n"
    "  vibeshine status                   Show machine service status\n"
    "  sudo sunshine-enhanced logs                 Show recent service logs\n"
    "  sudo sunshine-enhanced configure USER       Select the desktop owner and migrate settings\n"
    "  sudo sunshine-enhanced migrate              Prepare existing settings after an upgrade\n"
    "  sudo sunshine-enhanced driver install       Install/update the virtual-display driver\n"
    "  sudo sunshine-enhanced driver status        Show virtual-display driver status\n"
    "  sudo sunshine-enhanced reset                Erase settings and pairings; ends active streams\n";

  // A missing optional means this is a normal host invocation. An empty vector
  // denotes a recognized command with invalid arguments; it must never fall
  // through to configuration parsing or start another host.
  inline std::optional<std::vector<const char *>> command(int argc, char **argv) {
    if (argc < 2) {
      return std::nullopt;
    }
    const std::string_view name {argv[1]};
    constexpr auto machine = "/usr/libexec/vibeshine/sunshine-enhanced-machine-host";
    if (name == "configure") {
      if (argc == 3 && argv[2][0] != '\0' && argv[2][0] != '-') {
        return std::vector<const char *> {machine, "configure", argv[2]};
      }
    } else if (name == "migrate" || name == "authorize-commands" || name == "reset") {
      // authorize-commands is retired; the helper explains that commands now
      // follow their own "Run elevated" setting instead of an allowlist.
      if (argc == 2) {
        return std::vector<const char *> {machine, name == "migrate" ? "configure-auto" : argv[1]};
      }
    } else if (name == "driver") {
      if (argc == 3 && (std::string_view {argv[2]} == "install" || std::string_view {argv[2]} == "status")) {
        return std::vector<const char *> {"/usr/libexec/vibeshine/vibeshine-drm-install", argv[2]};
      }
    } else if (name == "status") {
      if (argc == 2) {
        return std::vector<const char *> {"/usr/bin/systemctl", "--no-pager", "--full", "status",
                                        "sunshine-enhanced-session-controller.service", "sunshine-enhanced-session-exec.socket", "sunshine-enhanced.service"};
      }
    } else if (name == "logs") {
      if (argc == 2) {
        return std::vector<const char *> {"/usr/bin/journalctl", "--no-pager", "-n", "200",
                                        "-u", "sunshine-enhanced-session-controller.service", "-u", "sunshine-enhanced-session-exec@.service",
                                        "-u", "sunshine-enhanced.service"};
      }
    } else if (name != "paths" && name != "maintenance-help") {
      return std::nullopt;
    }
    return std::vector<const char *> {};
  }

  inline std::optional<int> dispatch(int argc, char **argv) {
    auto arguments = command(argc, argv);
    if (!arguments) {
      return std::nullopt;
    }
    if (argc == 2 && std::string_view {argv[1]} == "paths") {
      std::puts("Native Linux package locations:\n"
                "  Settings, credentials, pairings, apps: /var/lib/sunshine-enhanced\n"
                "  Configuration file: /var/lib/sunshine-enhanced/sunshine-enhanced.conf\n"
                "  Administrator policy: /etc/sunshine-enhanced\n"
                "  Temporary session data: /run/sunshine-enhanced\n"
                "  Programs: /usr/bin/sunshine-enhanced, /usr/libexec/vibeshine\n"
                "  Assets: /usr/share/sunshine-enhanced\n"
                "  Logs: sudo sunshine-enhanced logs\n"
                "  Legacy user settings (imported once): ~/.config/sunshine-enhanced");
      return 0;
    }
    if (argc == 2 && std::string_view {argv[1]} == "maintenance-help") {
      std::fputs(help, stdout);
      return 0;
    }
    if (arguments->empty()) {
      std::fputs(help, stderr);
      return 2;
    }
    arguments->push_back(nullptr);
    // Fixed executables and separate arguments: no shell, PATH search, or
    // privilege escalation. Administrative helpers enforce their own UID check.
    execv(arguments->front(), const_cast<char *const *>(arguments->data()));
    std::fprintf(stderr, "Sunshine Enhanced: cannot execute %s: %s\n", arguments->front(), std::strerror(errno));
    return 1;
  }
}  // namespace platf::linux_cli
