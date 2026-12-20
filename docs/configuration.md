# Configuration

Sunshine will work with the default settings for most users. In some cases you may want to configure Sunshine further.

The default location for the configuration file is listed below. You can use another location if you
choose, by passing in the full configuration file path as the first argument when you start Sunshine.

**Example**
```bash
sunshine ~/sunshine_config.conf
```

The default location of the `apps.json` is the same as the configuration file. You can use a custom
location by modifying the configuration file.

**Default Config Directory**

| OS    | Location                          |
|-------|-----------------------------------|
| macOS | @code{}~/.config/sunshine@endcode |

Sunshine Enhanced's settings window writes this file. You can also edit the `conf` file in a text editor,
using the examples below as reference.

## General

### locale

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The locale used for Sunshine's user interface.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            en
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            locale = en
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="20">Choices</td>
        <td>bg</td>
        <td>Bulgarian</td>
    </tr>
    <tr>
        <td>cs</td>
        <td>Czech</td>
    </tr>
    <tr>
        <td>de</td>
        <td>German</td>
    </tr>
    <tr>
        <td>en</td>
        <td>English</td>
    </tr>
    <tr>
        <td>en_GB</td>
        <td>English (UK)</td>
    </tr>
    <tr>
        <td>en_US</td>
        <td>English (United States)</td>
    </tr>
    <tr>
        <td>es</td>
        <td>Spanish</td>
    </tr>
    <tr>
        <td>fr</td>
        <td>French</td>
    </tr>
    <tr>
        <td>it</td>
        <td>Italian</td>
    </tr>
    <tr>
        <td>ja</td>
        <td>Japanese</td>
    </tr>
    <tr>
        <td>ko</td>
        <td>Korean</td>
    </tr>
    <tr>
        <td>pl</td>
        <td>Polish</td>
    </tr>
    <tr>
        <td>pt</td>
        <td>Portuguese</td>
    </tr>
    <tr>
        <td>pt_BR</td>
        <td>Portuguese (Brazilian)</td>
    </tr>
    <tr>
        <td>ru</td>
        <td>Russian</td>
    </tr>
    <tr>
        <td>sv</td>
        <td>Swedish</td>
    </tr>
    <tr>
        <td>tr</td>
        <td>Turkish</td>
    </tr>
    <tr>
        <td>uk</td>
        <td>Ukranian</td>
    </tr>
    <tr>
        <td>zh</td>
        <td>Chinese (Simplified)</td>
    </tr>
    <tr>
        <td>zh_TW</td>
        <td>Chinese (Traditional)</td>
    </tr>
</table>

### sunshine_name

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The name displayed by Moonlight.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">PC hostname</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            sunshine_name = Sunshine
            @endcode</td>
    </tr>
</table>

### min_log_level

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The minimum log level printed to standard out.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            info
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            min_log_level = info
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="7">Choices</td>
        <td>verbose</td>
        <td>All logging message.
            @attention{This may negatively affect streaming performance.}</td>
    </tr>
    <tr>
        <td>debug</td>
        <td>Debug log messages and higher.
            @attention{This may negatively affect streaming performance.}</td>
    </tr>
    <tr>
        <td>info</td>
        <td>Informational log messages and higher.</td>
    </tr>
    <tr>
        <td>warning</td>
        <td>Warning log messages and higher.</td>
    </tr>
    <tr>
        <td>error</td>
        <td>Error log messages and higher.</td>
    </tr>
    <tr>
        <td>fatal</td>
        <td>Only fatal log messages.</td>
    </tr>
    <tr>
        <td>none</td>
        <td>No log messages.</td>
    </tr>
</table>

### global_prep_cmd

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            A list of commands to be run before/after all applications.
            If any of the prep-commands fail, starting the application is aborted.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            []
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            global_prep_cmd = [{"do":"nircmd.exe setdisplay 1280 720 32 144","elevated":true,"undo":"nircmd.exe setdisplay 2560 1440 32 144"}]
            @endcode</td>
    </tr>
</table>

### notify_pre_releases

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Whether to be notified of new pre-release versions of Sunshine.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            notify_pre_releases = disabled
            @endcode</td>
    </tr>
</table>

### update_check_interval

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Interval in seconds between automatic checks for new Sunshine releases. Set to 0 to disable periodic checking.
            Checks are date-based: Sunshine compares its build date to the latest release (and pre-releases if enabled) and notifies when a newer build is available.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            86400
            @endcode (24 hours)</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            update_check_interval = 14400
            @endcode</td>
    </tr>
</table>

### system_tray

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Show icon in system tray and display desktop notifications.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            system_tray = enabled
            @endcode</td>
    </tr>
</table>

### lid_close_ends_streams

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            End streams when a MacBook's lid closes. When the lid closes, the running app quits, or
            the stream ends if no app is running.
            @note{Turn this off to keep streaming with the lid closed. That only works while the Mac
            stays awake, which is up to macOS (for example, a Mac on power with an external display)
            or another utility that keeps it awake. Sunshine Enhanced doesn't change power settings or keep
            the Mac awake itself, and it still ends streams when the Mac goes to sleep.}
            @note{Applies to macOS only.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            lid_close_ends_streams = disabled
            @endcode</td>
    </tr>
</table>

### display_off_on_client_disconnect

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Turn the Mac's displays off when the last stream ends because its client went away: the
            client disconnected or stopped answering, or was disconnected from the host. Without
            this, the screen stays on after a remote session until macOS's own display sleep timer
            runs out. A paused session counts: leaving the game running doesn't keep the screen on.
            @note{The displays turn off 10 seconds after the disconnect, once displays turned off for
            the stream are back on and settled, so a client that reconnects right away doesn't find
            the screen off. Using the Mac's own keyboard, mouse, or trackpad in the meantime, or a
            stream starting, leaves the displays on. While a paused session keeps its virtual
            display, the displays are turned off again after it's removed.}
            @note{The Mac locks too only if Lock Screen settings ask for a password when the display
            turns off. A stream ended by the host, as when the app exits or the lid closes, leaves
            the displays alone.}
            @note{Applies to macOS only.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            disabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            display_off_on_client_disconnect = enabled
            @endcode</td>
    </tr>
</table>

<!-- The update command mechanism was removed. Sunshine now only notifies about updates. -->

## Input

### controller

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Whether to allow controller input from the client.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            controller = enabled
            @endcode</td>
    </tr>
</table>

### gamepad

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The type of gamepad to emulate on the host.
            @note{macOS has no virtual gamepad driver, so Sunshine Enhanced does not emulate gamepads
            and this setting has no effect.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            auto
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            gamepad = auto
            @endcode</td>
    </tr>
</table>

### back_button_timeout

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            If the Back/Select button is held down for the specified number of milliseconds,
            a Home/Guide button press is emulated.
            @tip{If back_button_timeout < 0, then the Home/Guide button will not be emulated.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            -1
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            back_button_timeout = 2000
            @endcode</td>
    </tr>
</table>

### guide_button_key

The raw client keyboard virtual-key code to consume as a held Home/Guide button.
`0` (default) disables the binding; values `1` through `255` enable it. For example,
set `guide_button_key = 124` and map a Steam Input chord to F13 on the client.
The key is matched before `keybindings` and host shortcuts. No host keyboard event
or keyboard repeat is generated for the bound key.

Only the configured controller slot of the client sending the key is targeted.
Both keyboard and controller input must be enabled, and that controller must
already be connected. A press without a connected target is consumed; connecting
or reconnecting a controller while the key is held does not press Guide. Release
and press the key again. Key-up releases the binding, including after input is
disabled. Controller removal and session disconnect clear its held Guide state.
Sunshine Enhanced clients also need both keyboard and controller permissions for this
binding. Revoking either permission releases the binding's held Guide state.
Native Guide remains independent. The existing `back_button_timeout` is unchanged;
set it below `0` if the Back/Select shortcut is unwanted.

The binding and target slot are captured for each new session using file/command
line settings, then that session's application overrides, then its client overrides.
Concurrent clients can select different keys and slots, including disabling the
binding. Global, app or per-client changes apply to new sessions; WebRTC input
reconnection and capture replacement keep the registered session's settings.

### guide_button_controller

Client-relative controller slot for `guide_button_key`, from `0` through `15`.
The default `0` selects the sending client's first controller, never the first
controller of another client. This option does not create or redirect controllers.

### keyboard

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Whether to allow keyboard input from the client.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            keyboard = enabled
            @endcode</td>
    </tr>
</table>

### key_repeat_delay

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The initial delay, in milliseconds, before repeating keys. Controls how fast keys will
            repeat themselves.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            500
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            key_repeat_delay = 500
            @endcode</td>
    </tr>
</table>

### key_repeat_frequency

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            How often keys repeat every second.
            @tip{This configurable option supports decimals.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            24.9
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            key_repeat_frequency = 24.9
            @endcode</td>
    </tr>
</table>

### key_rightalt_to_key_win

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">It may be possible that you cannot send the Command key from Moonlight directly. In those cases it may be useful to
            make Sunshine treat the Right Alt key as the Command key.
            </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            disabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            key_rightalt_to_key_win = enabled
            @endcode</td>
    </tr>
</table>

### mouse

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Whether to allow mouse input from the client.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            mouse = enabled
            @endcode</td>
    </tr>
</table>

### high_resolution_scrolling

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            When enabled, Sunshine will pass through high resolution scroll events from Moonlight clients.
            <br>
            This can be useful to disable for older applications that scroll too fast with high resolution scroll
            events.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            high_resolution_scrolling = enabled
            @endcode</td>
    </tr>
</table>

### native_pen_touch

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            When enabled, Sunshine will pass through native pen/touch events from Moonlight clients.
            <br>
            This can be useful to disable for older applications without native pen/touch support.
            <br>
            <br>
            On macOS, a pen is posted as a tablet device, so apps that read pressure, tilt, and the eraser
            see them. Fingers are emulated by default: a tap clicks, one or two fingers scroll, and
            holding a finger before moving it drags. This needs the same Accessibility permission as mouse and keyboard input.
            <br>
            <br>
            On macOS 27 and later, fingers can reach the Mac as a real touchscreen instead. That needs a build
            you sign yourself with a capability from Apple, and a Moonlight client that sends native touch. See [Direct touch on macOS 27](macos_touch.md).
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            native_pen_touch = enabled
            @endcode</td>
    </tr>
</table>

### keybindings

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Sometimes it may be useful to map keybindings.
            @tip{Key codes are the Windows virtual key codes that Moonlight sends.}
            @hint{keybindings needs to have a multiple of two elements.}
            @note{This option is not available in the UI. A PR would be welcome.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            [
              0x10, 0xA0,
              0x11, 0xA2,
              0x12, 0xA4
            ]
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            keybindings = [
              0x10, 0xA0,
              0x11, 0xA2,
              0x12, 0xA4,
              0x4A, 0x4B
            ]
            @endcode</td>
    </tr>
</table>

### dualsense_haptics_gain

Strength control for native DualSense waveform haptics. Default: `1.0`. Allowed range: `0.0` to `4.0`.

Use `1.5` for a gentle boost, `2.0` for a stronger boost, or `0.0` to mute
waveform haptics. Above `1.0`, the quieter active actuator sets the requested
amplification. Both actuators receive the same increase in normalized peak
strength, preserving the gap between their peaks within each 5 ms packet.
For example, peaks of 20% and 90% can become 30% and 100% while keeping their
70 percentage point gap. Available headroom limits the shared lift; a full-scale
peak leaves both actuators unchanged. Silent actuators remain silent.

Each channel's waveform is scaled linearly within the packet, preserving its
shape and zero crossings without hard clipping or adding a sample offset.
The strongest recent peak remains the headroom reference for 100 ms, then
releases over 200 ms, retaining contrast when a quieter effect follows a strong
one. Increases in lift ease over 20 ms; reductions apply immediately when
headroom shrinks. Smoothing is independent per controller. Brief silent gaps
retain recent peak history; 100 ms of silence, sequence gaps, packet gaps over
50 ms, or strength changes reset it. No packets are buffered
and no playback latency is added.

This preserves the measured peak-strength gap between actuator channels, not
the differences between individual game effects already mixed into one channel.
Recent peak history helps preserve contrast across nearby effects, but future
peaks cannot be predicted and exact gaps across time are not guaranteed. 16-bit
rounding can change the measured gap by about one sample. At `1.0`, the signal is unchanged; below `1.0`, it is
attenuated linearly. Ordinary rumble and adaptive triggers are unaffected.
Requires a client and controller with waveform haptics support.

```ini
dualsense_haptics_gain = 1.5
```

## Audio/Video

### audio_sink

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The name of an input device to capture instead of the bundled virtual speaker.
            @tip{Leave this empty. Sunshine Enhanced then streams what plays through its
            virtual speaker, or uses the system audio tap when the speaker driver is not installed.
            Set it only to capture a specific input device, such as a loopback device.}
            @attention{If you want to mute the host speakers, use
            [virtual_sink](#virtual_sink) instead.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">Empty: stream the virtual speaker.</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            audio_sink = BlackHole 2ch
            @endcode</td>
    </tr>
</table>

### virtual_sink

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The output device the host plays through while a stream mutes the host speakers.
            @tip{See [audio_sink](#audio_sink)!}
            @tip{Leave this empty to use the bundled Sunshine Enhanced virtual speaker.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">n/a</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            virtual_sink = BlackHole 2ch
            @endcode</td>
    </tr>
</table>

### audio_format

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Selects the encoded audio format sent to a compatible client. Opus remains the default.
            AC-3 (Dolby Digital) and E-AC-3 (Dolby Digital Plus) are offered only when the linked FFmpeg build
            includes the selected encoder. The client must explicitly accept the exact codec offer; otherwise
            Sunshine Enhanced falls back to Opus. Dolby supports stereo and 5.1 channels.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2"><code>opus</code></td>
    </tr>
    <tr><td>Choices</td><td>opus</td><td>Use Opus encoding.</td></tr>
    <tr><td></td><td>ac3</td><td>Use Dolby Digital AC-3 encoding.</td></tr>
    <tr><td></td><td>eac3</td><td>Use Dolby Digital Plus E-AC-3 encoding.</td></tr>
    <tr><td>Example</td><td colspan="2"><code>audio_format = ac3</code></td></tr>
</table>

### high_quality_audio

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            When AC-3 or E-AC-3 is accepted by the client, selects a higher Dolby bitrate at the cost of increased
            network bandwidth. Stereo uses 128 kbit/s by default or 192 kbit/s with high quality; AC-3 5.1 uses
            384 or 640 kbit/s; E-AC-3 5.1 uses 192 or 384 kbit/s. This setting has no effect when Opus is selected.
        </td>
    </tr>
    <tr><td>Default</td><td colspan="2"><code>disabled</code></td></tr>
    <tr><td>Example</td><td colspan="2"><code>high_quality_audio = enabled</code></td></tr>
</table>

### stream_audio

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Whether to stream audio or not. Disabling this can be useful for streaming headless displays as second monitors.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            stream_audio = disabled
            @endcode</td>
    </tr>
</table>

### stream_mic

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Play the client's microphone on the host, through the virtual microphone, the
            "iPad Microphone (Sunshine Enhanced)" input device. While a client sends its microphone, the Mac records from
            the virtual microphone; when the stream ends, the Mac records from its previous input again.
            Clients that support it, such as VoidLink, send their microphone when the user turns it on.
            Microphone packets go to UDP port 48001 (the base port + 12), or over the cable with
            [USB wired streaming](configuration.md#usb_wired_streaming_enabled).
            @note{The virtual microphone is installed with the virtual speaker:
            run `sudo scripts/macos_install_virtual_speaker.sh`. Until it is installed, clients are told
            the host has no microphone.}
            @note{Only available on macOS.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            stream_mic = disabled
            @endcode</td>
    </tr>
</table>

### adapter_name

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Select the video card you want to stream.
            @note{macOS: VideoToolbox encodes on the GPU macOS assigns, so this setting only changes
            the wording of encoder start-up errors. Leave it empty.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">Sunshine will select the default video card.</td>
    </tr>
</table>

### adapter_pnp_id

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Persistent identity paired with `adapter_name`. macOS does not use it; leave it empty.
            Do not configure this key by itself.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">Unset.</td>
    </tr>
</table>

### output_name

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Select the display number you want to stream.
            @tip{During Sunshine startup, you should see the list of detected displays:
            @code{}
            Info: Detecting displays
            Info: Detected display: Monitor-0 (id: 3) connected: true
            Info: Detected display: Monitor-1 (id: 2) connected: true
            @endcode
            Use the id value inside the parenthesis, e.g. `3`.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">Sunshine will select the default display.</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            output_name = 3
            @endcode</td>
    </tr>
</table>

### virtual_display_mode

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Select which display Sunshine should prepare before streaming. When set to one of the virtual options, Sunshine will manage a virtual display instead of relying on your physical monitor.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            per_client
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            virtual_display_mode = shared
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="3">Choices</td>
        <td>disabled</td>
        <td>Use the physical display selected via <code>output_name</code>.</td>
    </tr>
    <tr>
        <td>per_client</td>
        <td>Create a dedicated virtual display per client connection.</td>
    </tr>
    <tr>
        <td>shared</td>
        <td>Reuse a single virtual display for all clients. Faster reconnects, but only one virtual layout is maintained.</td>
    </tr>
</table>

### virtual_display_layout

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Controls how the virtual display is positioned relative to your physical monitors whenever <code>virtual_display_mode</code> is not <code>disabled</code>.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            automatic
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            virtual_display_layout = extended_primary_isolated
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="6">Choices</td>
        <td>automatic</td>
        <td><code>extended</code> for a client connected by USB or on the Mac's network, and <code>exclusive</code> for one that connects through the router, as when away from home.</td>
    </tr>
    <tr>
        <td>exclusive</td>
        <td>Deactivate every other monitor so only the virtual display remains visible.</td>
    </tr>
    <tr>
        <td>extended</td>
        <td>Keep all existing monitors active and simply add the virtual display as another screen.</td>
    </tr>
    <tr>
        <td>extended_primary</td>
        <td>Extend the desktop while promoting the virtual display to be the primary monitor.</td>
    </tr>
    <tr>
        <td>extended_isolated</td>
        <td>Extend the desktop but move the virtual display far away in the coordinate space so the mouse cannot accidentally reach it.</td>
    </tr>
    <tr>
        <td>extended_primary_isolated</td>
        <td>Combine the primary + isolated behaviors: the virtual display becomes primary while remaining far away from the physical monitors.</td>
    </tr>
</table>

On macOS, only `automatic`, `extended` and `exclusive` are offered: macOS keeps
displays next to each other and arranges them itself, so `extended_isolated`
behaves like `extended`, and the primary layouts like making the virtual display
the main display. An app can pick its own layout with `virtual-display-layout`
in its entry, as the default **Desktop**, **Desktop · Extend** and
**Desktop · Replace** apps do. Moonlight and VoidLink start the first app in
alphabetical order from **Start desktop**, which is **Desktop** (Automatic).

To tell home from away, `automatic` looks the client up in the Mac's ARP and NDP
neighbors. A device on the Mac's network has a hardware address of its own;
traffic the router forwards, such as a NAT66 port forward from the internet,
comes from the router's hardware address, and a client beyond the Mac's network
has none. macOS shows other devices' hardware addresses only to apps with Local
Network access, so Sunshine Enhanced needs it under **System Settings → Privacy &
Security → Local Network**. Without it every client counts as away, and the log
says so.

When the desktop is extended on macOS, Sunshine Enhanced remembers where you drag the
virtual display in **System Settings → Displays**, against the physical display
beside it, and puts it back there in later sessions, as the main display too if
you made it one. The positions are kept in `macos_virtual_display_positions` in
Sunshine Enhanced's configuration folder.

VoidLink can choose for itself in its settings for this host. **Target Display**
picks the virtual display or one of the Mac's physical displays for its streams,
in place of `virtual_display_mode` and `output_name`. **Use This Device As** picks
the virtual display's layout: **Primary Display** is `extended_primary`, **Only
Display** is `exclusive`, and **Secondary Display** is `extended`. Either one wins
over the app's and the device's own settings; **Auto** leaves it to them. A
stream that starts while another is running shares that stream's display.
VoidLink offers these settings, and shows a beacon instead of the Wi-Fi symbol
next to the host, because Sunshine Enhanced reports itself as compatible with
Foundation Sunshine.

### virtual_display_keep_while_paused

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Keep the virtual display while a session is paused: when a client disconnects and the
            game keeps running, the virtual display stays, and so do any displays turned off by the
            exclusive layout, until the session resumes, the game quits, or
            [dd_paused_virtual_display_timeout_secs](#dd_paused_virtual_display_timeout_secs) passes.
            Turn it off to bring the displays back as soon as the stream ends.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            virtual_display_keep_while_paused = disabled
            @endcode</td>
    </tr>
</table>

### Remote Monitor display policy

The built-in **Remote Monitor** extends the current
desktop with a private virtual display. To stream another screen on the same
workstation, open a second Moonlight window, choose the same paired host, and
launch **Remote Monitor** again. Sunshine Enhanced resumes an available retained screen
first, or adds a display when the existing screens are already streaming. Each
window shows a separate host display. Running several windows at once requires
client support for unique streaming session IDs. **Disconnect Monitor** ends all
Remote Monitor screens for that pairing.

A normal per-client game and the first Remote Monitor screen share their display
identity and release their ownership independently. The disconnect settings
below determine whether each screen is retained when its stream ends.

Set placement, gap, alignment, and primary status under **Devices → Arrange client
displays** in the v2 interface. Selecting a physical display as a layout anchor
positions the client's virtual display relative to it; it does not select that
physical display for capture.

The ordinary top-level application fields `virtual-display-mode`,
`virtual-display-layout`, `virtual-screen`, `dd-configuration-option`, and
`display-output` do not select Remote Monitor's target or layout. The application
editors hide those controls for Remote Monitor and preserve existing values on
unrelated saves. Runtime `config-overrides` remain available and follow their
existing activation rules; they do not create a separate monitor target.

Additional Monitor profiles can be configured as applications with a fresh UUID
and `"remote-monitor-profile": true`. For example, add the following app to
`apps.json` while preserving the other entries (replace the example UUID for each
additional profile):

```json
{
  "name": "Work Monitor",
  "uuid": "f1a171c5-66eb-4cc1-8d15-9f8d20680845",
  "remote-monitor-profile": true,
  "image-path": "remote-session/remote-monitor.png",
  "config-overrides": { "remote_monitor_mute_audio": true }
}
```

Marked Remote Monitor profiles require a literal, non-nil UUID unique among all
configured applications. Fixed Resume, Disconnect, Terminate, Monitor, Input and
running-game control UUIDs are reserved, including case variants. The save API
rejects invalid or conflicting marked identities with an explicit validation
error before writing the catalog. Existing invalid marked entries remain in
apps.json for repair, are logged and omitted from the runtime catalog, and are
never converted to ordinary apps or assigned a replacement UUID. Legacy builtin
entries without the marker keep their existing control identity.

Steam sync preserves marked rows, including their provider metadata.
Their publication step rejects changes that would invalidate a previously valid
profile before writing the catalog or refreshing the runtime cache. An unchanged
already-invalid profile remains available for repair; this exception does not
promise to reject further conflicts while that profile is already omitted.

The marker is explicit: a matching title, copied artwork, or ordinary routing
fields do not turn an application into a Monitor profile. Profiles have distinct
catalogue identities and use the same paired client's stable private display.
The app allocator and launch routing share one identity policy for all current
and legacy built-in controls, including saved IDs and aliases. Existing valid
app IDs and unambiguous aliases remain usable. The running game's extra Resume
tile keeps its prior app/art-based numeric ID when free; otherwise it chooses a
free ID against every configured app and retained alias, including hidden apps.
Only that synthetic tile changes; configured app IDs and UUIDs remain stable.

Clients must refresh their catalogue after a control-ID migration or a catalogue
change that occupies a cached running tile's ID. A numeric-only cached tile has
no way to distinguish its old meaning from a newly configured app; the current
configured ID or alias takes that meaning. For contextual running tiles, a
supplied configured UUID selects that app, while the synthetic running UUID
continues to select Resume. Fixed numeric control IDs retain their control meaning.
Their commands and ordinary app display selectors are not executed. Profile
application overrides are copied when ownership is accepted; paired-client
overrides retain their existing precedence and activation rules. The two editors
preserve the marker and hide ineffective ordinary display selectors when editing
an existing profile. The v2 editor's advanced JSON can add the marker; a dedicated
profile creation/target selector is not yet available.

Only one Monitor profile is retained per paired client. Transport loss and
**Resume** keep that selected UUID and its application overrides, including after
its entry is renamed, edited, or deleted. Launching another profile (including
the built-in Monitor) returns a conflict until **Disconnect Monitor** completes.
After Disconnect, a fresh launch reads the current profile configuration. The
built-in Monitor preserves its existing live-configuration behavior. Profiles
can coexist with another client's Monitor and with the same client's normal
per-client game without replacing the stable display identity.

Shared virtual targets and physical capture targets remain unsupported. A normal
application can select a display using ordinary app routing, but follows the
normal game lifecycle and does not acquire an independent monitor role alongside
a running game.

### remote_monitor_mute_audio

Do not capture or transmit host audio for Remote Monitor sessions. Video and
input continue normally. The default is `false`.

### remote_monitor_disconnect_on_stream_end

Release a client's owned Remote Monitor display when its RTSP stream ends. The
default is `false`, which retains the display identity and requested topology
after transport loss so that the paired client can Resume it.

### remote_monitor_disconnect_on_client_disconnect

Release a retained Remote Monitor when the paired client explicitly
disconnects. The default is `false`.

### remote_monitor_terminate_on_first_request

Allow an additional paired client to terminate the active game with its first
Terminate request. The original game client is unaffected. The default is
`false`.

### remote_monitor_confirm_app_replacement

Protect a running app while Sunshine Enhanced advertises the host as available for
warning-free Remote Input and Remote Monitor attachment. Selecting a different
normal app is rejected once and temporarily advertises the running app as
resumable to that paired client, allowing Moonlight to show its native close-app
warning on the next attempt. The confirmation window is 60 seconds. Disable
this option to replace the running app immediately. The default is `true`.

### dd_configuration_option

<table>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            verify_only
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            dd_configuration_option = ensure_only_display
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="5">Choices</td>
        <td>disabled</td>
        <td>Skip display automation.</td>
    </tr>
    <tr>
        <td>verify_only</td>
        <td>Verify that the display is active.</td>
    </tr>
    <tr>
        <td>ensure_active</td>
        <td>Activate the display if it's currently inactive.</td>
    </tr>
    <tr>
        <td>ensure_primary</td>
        <td>Activate the display if it's currently inactive and make it primary.</td>
    </tr>
    <tr>
        <td>ensure_only_display</td>
        <td>Activate the display if it's currently inactive and disable all others.</td>
    </tr>
</table>

Display preparation follows Client → Application → Global precedence. A client's
`dd_configuration_option` override wins over the application's dedicated or generic
preparation setting. A paired-client Verify Only override still takes precedence over an
app layout, and a per-client or per-app Disabled override still disables display
preparation. These overrides apply only to the session. A physical fallback
keeps its own display preparation.

### dd_config_revert_on_disconnect

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            When enabled, display configuration is reverted upon disconnect of all clients instead of app close or last session termination.
            This can be useful for returning to physical usage of the host machine without closing the active app.
            @warning{Some applications may not function properly when display configuration is changed while active.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}disabled@endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            dd_config_revert_on_disconnect = enabled
            @endcode</td>
    </tr>
</table>

### max_bitrate

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The maximum bitrate (in Kbps) that Sunshine will encode the stream at. If set to 0, it will always use the bitrate requested by Moonlight.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            0
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            max_bitrate = 5000
            @endcode</td>
    </tr>
</table>

### minimum_fps_target

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Sunshine tries to save bandwidth when content on screen is static or a low framerate. Because many clients expect a constant stream of video frames, a certain amount of duplicate frames are sent when this happens. This setting controls idle-frame timing, not a guaranteed delivered framerate. Leaving it unset uses 20 FPS. The configuration API returns saved keys only; an absent key does not mean zero.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            20
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="2">Choices</td>
        <td>0</td>
        <td>Use the capture/encoder path fallback. macOS ScreenCaptureKit uses one fifth of the stream's FPS, with a minimum of 10 FPS, for its keepalive timing.</td>
    </tr>
    <tr>
        <td>Greater than 0, up to 1000</td>
        <td>Specify the idle-frame timing target in FPS (positive values up to 1000, including fractions). Actual frame delivery depends on capture and encoding, so the effective minimum may differ.</td>
    </tr>
</table>

## Network

### upnp

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Sunshine will attempt to open ports for streaming over the internet.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            disabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            upnp = enabled
            @endcode</td>
    </tr>
</table>

### address_family

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Set the address family that Sunshine will use.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            ipv4
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            address_family = both
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="2">Choices</td>
        <td>ipv4</td>
        <td>IPv4 only</td>
    </tr>
    <tr>
        <td>both</td>
        <td>IPv4+IPv6</td>
    </tr>
</table>

### bind_address

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Set the IP address to bind Sunshine to. This is useful when you have multiple network interfaces
            and want to restrict Sunshine to a specific one. If not set, Sunshine will bind to all available
            interfaces (0.0.0.0 for IPv4 or :: for IPv6).
            <br><br>
            <strong>Note:</strong> The address must be valid for the system and must match the address family
            being used. When using IPv6, you can specify an IPv6 address even with address_family set to "both".
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            (empty - bind to all interfaces)
            @endcode</td>
    </tr>
    <tr>
        <td>Example (IPv4)</td>
        <td colspan="2">@code{}
            bind_address = 192.168.1.100
            @endcode</td>
    </tr>
    <tr>
        <td>Example (IPv6)</td>
        <td colspan="2">@code{}
            bind_address = 2001:db8::1
            @endcode</td>
    </tr>
    <tr>
        <td>Example (Loopback)</td>
        <td colspan="2">@code{}
            bind_address = 127.0.0.1
            @endcode</td>
    </tr>
</table>

### port

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Set the family of ports used by Sunshine.
            Changing this value will offset other ports as shown in config UI.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            47989
            @endcode</td>
    </tr>
    <tr>
        <td>Range</td>
        <td colspan="2">1029-65514</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            port = 47989
            @endcode</td>
    </tr>
</table>

### origin_web_ui_allowed

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The origin of the remote endpoint address that is not denied for HTTPS Web UI.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            lan
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            origin_web_ui_allowed = lan
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="3">Choices</td>
        <td>pc</td>
        <td>Only localhost may access the web ui</td>
    </tr>
    <tr>
        <td>lan</td>
        <td>Only LAN devices may access the web ui</td>
    </tr>
    <tr>
        <td>wan</td>
        <td>Anyone may access the web ui</td>
    </tr>
</table>

### csrf_allowed_origins

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Comma-separated list of additional allowed origins for CSRF protection. These origins will be
            appended to the default allowed origins (localhost variants and the configured web UI port).
            Requests from allowed origins can access state-changing API endpoints without CSRF tokens.
            <br><br>
            @attention{Only add origins you trust. Each origin must be a complete URL prefix
            including protocol and host (e.g., https://example.com). Port numbers are optional.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            (empty - uses built-in defaults: https://localhost, https://127.0.0.1, https://[::1],
            with configured UI port variants)
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            csrf_allowed_origins = https://myapp.local,https://custom.domain.com
            @endcode</td>
    </tr>
</table>

### external_ip

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            If no external IP address is given, Sunshine will attempt to automatically detect external ip-address.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">Automatic</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            external_ip = 123.456.789.12
            @endcode</td>
    </tr>
</table>

### usb_wired_streaming_enabled

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Offer this host to VoidLink on an iPad connected to this Mac by a USB cable. VoidLink then streams
            over the cable instead of the network: each GameStream port is relayed through macOS's usbmuxd to
            this host's loopback address, and video goes directly over the cable instead of over UDP. See
            [USB wired streaming](usb_stream_tunnel.md).
            @note{This option is only available on macOS. It needs a VoidLink version with USB streaming, and
            the iPad must trust this Mac.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            disabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            usb_wired_streaming_enabled = enabled
            @endcode</td>
    </tr>
</table>

### lan_encryption_mode

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            This determines when encryption will be used when streaming over your local network.
            @warning{Encryption can reduce streaming performance, particularly on less powerful hosts and clients.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            0
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            lan_encryption_mode = 0
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="3">Choices</td>
        <td>0</td>
        <td>encryption will not be used</td>
    </tr>
    <tr>
        <td>1</td>
        <td>encryption will be used if the client supports it</td>
    </tr>
    <tr>
        <td>2</td>
        <td>encryption is mandatory and unencrypted connections are rejected</td>
    </tr>
</table>

### wan_encryption_mode

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            This determines when encryption will be used when streaming over the Internet.
            @warning{Encryption can reduce streaming performance, particularly on less powerful hosts and clients.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            1
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            wan_encryption_mode = 1
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="3">Choices</td>
        <td>0</td>
        <td>encryption will not be used</td>
    </tr>
    <tr>
        <td>1</td>
        <td>encryption will be used if the client supports it</td>
    </tr>
    <tr>
        <td>2</td>
        <td>encryption is mandatory and unencrypted connections are rejected</td>
    </tr>
</table>

### ping_timeout

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            How long to wait, in milliseconds, for data from Moonlight before shutting down the stream.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            10000
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            ping_timeout = 10000
            @endcode</td>
    </tr>
</table>

### control_peer_timeout

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Host-side timeout thresholds, in milliseconds, for unacknowledged reliable control traffic.
            `0` leaves the ENet defaults unchanged (minimum 5000 ms, maximum 30000 ms).
            A positive value sets both thresholds for each new control peer. Accepted decimal values are
            0 through 86399999; higher values exceed ENet's timestamp comparison window.
            Each configuration apply starts from defaults: a missing, empty, malformed, negative or
            out-of-range value uses `0`, including when reloading a previously valid positive value.
            New peers take one snapshot of the last timeout published after successful configuration
            parsing. During a reload they can use the preceding value; a parsing failure does not publish
            a new timeout. Existing peers keep their connection-time thresholds.
            To tolerate short network drops, also raise `ping_timeout` and use a client with a matching
            retry window. The ping deadline or the client's own timeout can still end the stream earlier.
            This option does not delay explicit session termination or change session resume behavior.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            0
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            control_peer_timeout = 60000
            @endcode</td>
    </tr>
</table>

### video_max_batch_size_kb

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Maximum size in KiB for each outgoing video send batch.
            The default is 64 KiB.
            A lower value only reduces the maximum payload of an individual send call; it does not cap packets across successive
            calls before the next pacing wait or guarantee a smaller wire burst. Lower values may increase host-side send work.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            64
            @endcode</td>
    </tr>
    <tr>
        <td>Choices</td>
        <td colspan="2">16, 32, 64</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            video_max_batch_size_kb = 32
            @endcode</td>
    </tr>
</table>

### pacing_batch_demand_limit

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Experimental opt-in for ordinary video streams. When enabled, Sunshine Enhanced uses negotiated bitrate and FEC-expanded
            frame demand to limit the size of each outgoing send call. It leaves the ordinary pacing group,
            <code>pacing_max_bitrate_kbps</code> ceiling, and cumulative pacing deadline unchanged.
            It does not cap aggregate packets across successive calls before a pacing wait, guarantee a wire-level burst limit,
            or establish the cause of a reported streaming failure. It may increase host-side send work.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}false@endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            pacing_batch_demand_limit = true
            @endcode</td>
    </tr>
</table>

### pacing_group_demand_limit

Experimental opt-in for ordinary video streams. Derive a fixed pacing quantum
from the negotiated bitrate and this frame's actual FEC-expanded packet count.
This bounds each send call and uses the quantum as the pacing wait threshold.
A short FEC block tail can let a group exceed that threshold before the next
wait. It does not guarantee a wire-level burst limit. The existing `pacing_batch_demand_limit`
option remains an independent batch-only bound. Both options default to `false`.

When combined with `host_adaptive_pacing`, use the smaller group and the later
of the demand and adaptive deadlines. The operator's `pacing_max_bitrate_kbps`
ceiling always applies, and accepted packets retain their debt across frames.
Example: `pacing_group_demand_limit = true`.

### host_adaptive_pacing

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Experimental opt-in for ordinary H.264, HEVC and AV1 streams. Sunshine Enhanced spaces video packets using a rate that
            starts at twice the encoder bitrate or 1.25 times the stream's packetized wire demand (including FEC), whichever
            is higher, within the usual 800 Mbps ceiling. It then probes upward by up to 12.5% at most every half second,
            but only while video is busy, recent standard client pings arrive and the control stream's round trip time is
            stable and nonzero. Loss reported by the client during a probe restores the previous rate and extends the
            recovery hold (8 seconds, up to a minute). Outside probes, the rate is halved only after two distinct failed
            frames, or several recovered frames missing at least 2% of the packets sent, in a half-second sample.
            The rate never drops below 1.25 times the current wire demand unless the configured ceiling is lower.
            A nonzero <code>pacing_max_bitrate_kbps</code> remains a hard UDP-datagram ceiling, including cumulative
            pacing debt across frames. <code>pacing_batch_demand_limit</code> remains an independent per-call batch bound.
            Encoder bitrate and frame rate never change.
            <br><br>
            Loss reports (<code>SS_FRAME_FEC_STATUS</code>) come from Moonlight clients that send them to Sunshine-family
            hosts. Clients that do not send them cannot trigger a cut or reject a probe, so
            such a stream keeps its conservative starting rate or probes without loss feedback. Startup adds transmission time, mostly to a large first
            keyframe. Batches hold at most about one millisecond of traffic at the selected rate.
            This does not guarantee a wire-level burst limit or establish the cause of a reported streaming failure.
            Rate changes are logged at info level.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}false@endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            host_adaptive_pacing = true
            @endcode</td>
    </tr>
</table>

## Config Files

### file_apps

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The application configuration file path. The file contains a JSON formatted list of applications that
            can be started by Moonlight.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            apps.json
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            file_apps = apps.json
            @endcode</td>
    </tr>
</table>

### credentials_file

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The file where user credentials for the UI are stored.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            sunshine_state.json
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            credentials_file = sunshine_state.json
            @endcode</td>
    </tr>
</table>

### session_token_ttl_seconds

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Web UI session timeout in seconds. Determines how long a login session remains valid before re-authentication is required.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            7200
            @endcode (2 hours)
        </td>
    </tr>
    <tr>
        <td>Notes</td>
        <td colspan="2">
            For higher security on shared systems, reduce this value (e.g. 3600 for 1 hour). Minimum is 1 second.
        </td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            session_token_ttl_seconds = 3600
            @endcode</td>
    </tr>
</table>

### remember_me_refresh_token_ttl_seconds

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Time-to-live for remember-me refresh tokens, in seconds.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}604800@endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            remember_me_refresh_token_ttl_seconds = 259200
            @endcode</td>
    </tr>
</table>

### log_path

<table>
    <tr>
    <td>Description</td>
        <td colspan="2">
            Determines where Sunshine stores log sessions. When this value points to a file (the default),
            Sunshine keeps a rolling <code>logs</code> folder next to that file and keeps the last 30 sessions,
            each capped at about 10 MiB by rolling ~2MB log files. Pointing to a directory stores the
            <code>logs</code> folder at the specified location.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            sunshine.log
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            log_path = sunshine.log
            @endcode</td>
    </tr>
</table>

### pkey

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The private key used for the web UI and Moonlight client pairing. For best compatibility,
            this should be an RSA-2048 private key.
            @warning{Not all Moonlight clients support ECDSA keys or RSA key lengths other than 2048 bits.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            credentials/cakey.pem
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            pkey = /dir/pkey.pem
            @endcode</td>
    </tr>
</table>

### cert

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The certificate used for the web UI and Moonlight client pairing. For best compatibility,
            this should have an RSA-2048 public key.
            @warning{Not all Moonlight clients support ECDSA keys or RSA key lengths other than 2048 bits.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            credentials/cacert.pem
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            cert = /dir/cert.pem
            @endcode</td>
    </tr>
</table>

### file_state

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The file where current state of Sunshine is stored.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            sunshine_state.json
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            file_state = sunshine_state.json
            @endcode</td>
    </tr>
</table>

### vibeshine_file_state

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The file used by new Sunshine Enhanced features to persist web authentication tokens and notification state.
            If left unset, it defaults to <code>vibeshine_state.json</code> in the same directory as other Sunshine Enhanced data.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            vibeshine_state.json
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            vibeshine_file_state = vibeshine_state.json
            @endcode</td>
    </tr>
</table>

## Advanced

### fec_percentage

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Percentage of error correcting packets per data packet in each video frame.
            Set to <code>0</code> to disable standard forward error correction.
            @warning{Higher values can correct for more network packet loss,
            but at the cost of increasing bandwidth usage.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            20
            @endcode</td>
    </tr>
    <tr>
        <td>Range</td>
        <td colspan="2">0-255</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            fec_percentage = 20
            @endcode</td>
    </tr>
</table>

### min_threads

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Minimum number of CPU threads used for encoding.
            @note{Increasing the value slightly reduces encoding efficiency, but the tradeoff is usually worth it to
            gain the use of more CPU cores for encoding. The ideal value is the lowest value that can reliably encode
            at your desired streaming settings on your hardware.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            2
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            min_threads = 2
            @endcode</td>
    </tr>
</table>

### hevc_mode

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Allows the client to request HEVC Main or HEVC Main10 video streams.
            @warning{HEVC is more CPU-intensive to encode, so enabling this may reduce performance when using software
            encoding.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            0
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            hevc_mode = 2
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="4">Choices</td>
        <td>0</td>
        <td>advertise support for HEVC based on encoder capabilities (recommended)</td>
    </tr>
    <tr>
        <td>1</td>
        <td>do not advertise support for HEVC</td>
    </tr>
    <tr>
        <td>2</td>
        <td>advertise support for HEVC Main profile</td>
    </tr>
    <tr>
        <td>3</td>
        <td>advertise support for HEVC Main and Main10 (HDR) profiles</td>
    </tr>
</table>

### av1_mode

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Allows the client to request AV1 Main 8-bit or 10-bit video streams.
            @warning{AV1 is more CPU-intensive to encode, so enabling this may reduce performance when using software
            encoding.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            0
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            av1_mode = 2
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="4">Choices</td>
        <td>0</td>
        <td>advertise support for AV1 based on encoder capabilities (recommended)</td>
    </tr>
    <tr>
        <td>1</td>
        <td>do not advertise support for AV1</td>
    </tr>
    <tr>
        <td>2</td>
        <td>advertise support for AV1 Main 8-bit profile</td>
    </tr>
    <tr>
        <td>3</td>
        <td>advertise support for AV1 Main 8-bit and 10-bit (HDR) profiles</td>
    </tr>
</table>

### encoder

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Force a specific encoder.
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">Sunshine will use the first encoder that is available.</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            encoder = videotoolbox_native
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="3">Choices</td>
        <td>videotoolbox_native</td>
        <td>Native synchronous Apple VideoToolbox hardware encoder, preferred by automatic selection on macOS
            for zero-queue frame delivery, exact on-demand IDR, real encode-latency reporting, and live bitrate updates.
            @note{Applies to macOS only.}</td>
    </tr>
    <tr>
        <td>videotoolbox</td>
        <td>Legacy FFmpeg-based Apple VideoToolbox encoder. Select this explicitly on macOS to fall back
            from @code{}videotoolbox_native@endcode.
            @note{Applies to macOS only.}</td>
    </tr>
    <tr>
        <td>software</td>
        <td>Encoding occurs on the CPU</td>
    </tr>
</table>

## VideoToolbox Encoder

### vt_coder

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The entropy encoding to use.
            @note{This option only applies when using macOS.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            auto
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            vt_coder = auto
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="3">Choices</td>
        <td>auto</td>
        <td>let ffmpeg decide</td>
    </tr>
    <tr>
        <td>cabac</td>
        <td>context adaptive binary arithmetic coding - faster decode</td>
    </tr>
    <tr>
        <td>cavlc</td>
        <td>context adaptive variable-length coding - higher quality</td>
    </tr>
</table>

### vt_software

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Force Video Toolbox to use software encoding.
            @note{This option only applies when using macOS.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            auto
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            vt_software = auto
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="4">Choices</td>
        <td>auto</td>
        <td>let ffmpeg decide</td>
    </tr>
    <tr>
        <td>disabled</td>
        <td>disable software encoding</td>
    </tr>
    <tr>
        <td>allowed</td>
        <td>allow software encoding</td>
    </tr>
    <tr>
        <td>forced</td>
        <td>force software encoding</td>
    </tr>
</table>

### vt_realtime

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            Realtime encoding.
            @note{This option only applies when using macOS.}
            @warning{Disabling realtime encoding might result in a delayed frame encoding or frame drop.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            enabled
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            vt_realtime = enabled
            @endcode</td>
    </tr>
</table>

## Software Encoder

### sw_preset

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The encoder preset to use.
            @note{This option only applies when using software [encoder](#encoder).}
            @note{From [FFmpeg](https://trac.ffmpeg.org/wiki/Encode/H.264#preset).
            <br>
            <br>
            A preset is a collection of options that will provide a certain encoding speed to compression ratio. A slower
            preset will provide better compression (compression is quality per filesize). This means that, for example, if
            you target a certain file size or constant bit rate, you will achieve better quality with a slower preset.
            Similarly, for constant quality encoding, you will simply save bitrate by choosing a slower preset.
            <br>
            <br>
            Use the slowest preset that you have patience for.}
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            superfast
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            sw_preset = superfast
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="9">Choices</td>
        <td>ultrafast</td>
        <td>fastest</td>
    </tr>
    <tr>
        <td>superfast</td>
        <td></td>
    </tr>
    <tr>
        <td>veryfast</td>
        <td></td>
    </tr>
    <tr>
        <td>faster</td>
        <td></td>
    </tr>
    <tr>
        <td>fast</td>
        <td></td>
    </tr>
    <tr>
        <td>medium</td>
        <td></td>
    </tr>
    <tr>
        <td>slow</td>
        <td></td>
    </tr>
    <tr>
        <td>slower</td>
        <td></td>
    </tr>
    <tr>
        <td>veryslow</td>
        <td>slowest</td>
    </tr>
</table>

### sw_tune

<table>
    <tr>
        <td>Description</td>
        <td colspan="2">
            The tuning preset to use.
            @note{This option only applies when using software [encoder](#encoder).}
            @note{From [FFmpeg](https://trac.ffmpeg.org/wiki/Encode/H.264#preset).
            <br>
            <br>
            You can optionally use -tune to change settings based upon the specifics of your input.
            }
        </td>
    </tr>
    <tr>
        <td>Default</td>
        <td colspan="2">@code{}
            zerolatency
            @endcode</td>
    </tr>
    <tr>
        <td>Example</td>
        <td colspan="2">@code{}
            sw_tune = zerolatency
            @endcode</td>
    </tr>
    <tr>
        <td rowspan="6">Choices</td>
        <td>film</td>
        <td>use for high quality movie content; lowers deblocking</td>
    </tr>
    <tr>
        <td>animation</td>
        <td>good for cartoons; uses higher deblocking and more reference frames</td>
    </tr>
    <tr>
        <td>grain</td>
        <td>preserves the grain structure in old, grainy film material</td>
    </tr>
    <tr>
        <td>stillimage</td>
        <td>good for slideshow-like content</td>
    </tr>
    <tr>
        <td>fastdecode</td>
        <td>allows faster decoding by disabling certain filters</td>
    </tr>
<tr>
        <td>zerolatency</td>
        <td>good for fast encoding and low-latency streaming</td>
    </tr>
</table>

## Steam Integration

### steam_enabled

Enables local Steam library discovery, synchronization, and launch support. Disabled by default.

Default: `false`

### steam_auto_sync

Synchronizes the games selected by the Steam policy into `apps.json` when
configuration is applied and checks for manifest, local play-history, library,
metadata, and artwork changes every 30 seconds while Sunshine Enhanced is running.
Steam-managed entries use stable Steam IDs; manual entries
are preserved.

Default: `false`

### steam_sync_all_installed

Synchronizes every installed Steam game. Disable this to use the recent-game
count and age policy instead.

Default: `false`

### steam_recent_games

Maximum number of installed games to synchronize, ordered by Steam's local
`LastPlayed` timestamp, when `steam_sync_all_installed` is disabled. Set to `0`
to disable recent-game synchronization. Exclusions and tool filtering apply
before the limit.

Default: `10`

### steam_recent_max_age_days

Excludes games last played more than this many days ago from recent-game
synchronization. Set to `0` for no age limit.

Default: `30`

### steam_autosync_remove_uninstalled

When enabled, Steam-managed entries whose installed manifest disappears are
removed during synchronization. Manual entries are never
removed by this provider. Recent-only synchronization always removes managed
games that leave the selected recent set so the configured limit remains
effective.

Default: `true`

### steam_exclude_games

JSON array of Steam app IDs (or objects containing `id` and optional `name`) to
exclude from Steam synchronization. A legacy comma-separated list is accepted
as well. Object names are used only when no ID is supplied, so a game rename
cannot accidentally exclude a different app. Example:

`steam_exclude_games = [{"id":"228980","name":"Steamworks Common Redistributables"},{"id":"570"}]`

Steam compatibility/runtime/tool manifests are also excluded by default based
on their manifest type and known runtime IDs. Set `steam_include_tools = true`
to import those records intentionally.

### steam_big_picture_on_stream

Open Steam Big Picture before launching a synchronized game through Steam.
Ending the app session exits Big Picture even if it was already open. A
resumable disconnect leaves Big Picture open. This setting applies to
Steam-mediated launches.

Default: disabled.

### steam_include_tools

Includes Steam manifests marked as tools, runtimes, configuration, DLC, music,
or video. This is intended for users who deliberately want those records in
their catalog.

Default: `false`

The manual application picker shows installed, importable Steam games by
default. Sunshine Enhanced also reads Steam's local user
play-history and `appinfo.vdf` caches to rank installed games for recent-game
synchronization without requiring a Steam Web API key or a public profile.

## Advanced runtime and recovery options

### dd_paused_virtual_display_timeout_secs

Sets how long a paused virtual display may remain ready before the display helper releases it. Set `0` to disable the timeout.

### dd_virtual_display_scale

Sets the virtual-display scale override. The default, `0` (Retain), keeps your chosen scale for future streams. Choose an explicit percentage to change desktop scaling without changing the requested pixel resolution. The optional `-1` setting chooses a scale based on resolution.

On macOS, the virtual display looks like the requested resolution divided by the percentage. At `200`, it is Retina at the stream's resolution: a 2420x1668 stream looks like 1210x834. Higher values make text and controls larger: at `250` the same stream looks like 968x667, which macOS renders at 1936x1334 and the capture scales up to 2420x1668, as a Mac does for its built-in display's **Larger Text** setting. Values between `100` and `200` render above the stream's resolution and scale down, like **More Space**. `0` uses standard density (one point per pixel), and `-1` uses `200` above 1920x1200 and `100` otherwise.

### dd_wa_hdr_toggle

Enables the display-helper HDR-toggle workaround for display stacks that require an explicit HDR transition.

### dd_wa_hdr_toggle_delay

Sets the delay, in milliseconds, used by the display-helper HDR-toggle workaround.

### realtime_stats_enabled

Enables collection of the host and session statistics shown by the real-time statistics view.

### realtime_stats_poll_interval_ms

Sets the real-time statistics polling interval in milliseconds. Lower values refresh the dashboard more frequently.

### session_history_enabled

Enables persistent session-history recording.

### session_history_ttl_days

Sets the number of days to retain session-history records. Set `0` to retain records until another configured limit removes them.

### session_history_db_size_limit_mb

Sets the maximum on-disk size, in MiB, of the session-history database before older records are pruned.

### auto_capture_sink

Automatically selects the audio capture sink when no explicit virtual sink is configured.

### enable_discovery

Controls whether Sunshine Enhanced advertises itself for local-network discovery.

### enable_input_only_mode

Allows clients to connect in input-only mode without starting a video stream.

### enable_pairing

Controls whether new clients may pair with this host.

### envvar_compatibility_mode

Enables compatibility handling for legacy environment-variable based integrations.

### fallback_mode

Sets the display mode used when the requested streaming mode cannot be applied.

### global_state_cmd

Configures commands that run when any application changes streaming state.

### hide_tray_controls

Hides the interactive controls in the system-tray menu.

### keep_sink_default

Keeps the selected audio sink as the system default while streaming.

### legacy_ordering

Shows applications on devices in the order of the apps file. VoidLink and Moonlight sort by name, so the service puts invisible characters before each name that sort in that order. The Mac app turns this on when applications are rearranged.

### limit_framerate

Limits capture and encoding to the requested stream frame rate.

### pacing_max_bitrate_kbps

Sets a ceiling in Kbps on the shared video UDP payload pacer, including RTP/packet headers, FEC and any video encryption prefix. It does not include audio/control traffic or IP/link headers, and is not a limit on instantaneous NIC serialization speed.

Positive values reject a stream start or runtime bitrate increase when the combined nominal video demand cannot fit. Admission conservatively reserves per-frame padding and per-block FEC rounding/minimums at the negotiated bitrate and cadence; large IDR frames can still create temporary pacing debt. Reduce the requested video bitrate or explicitly raise the ceiling if admission fails. The host never raises this ceiling automatically.

Positive pacing deadlines use cumulative datagram bit-time, including rates below one packet per millisecond. A single packet may take several milliseconds of budget; admission does not impose a one-packet/ms minimum. Long positive-cap waits use sleep requests of at most one millisecond between media cancellation checks.

Set `0` to preserve the existing legacy/adaptive pacing behavior without this admission check.

### packetsize

Sets the maximum network packet size used for streaming. Set `0` to use the default behavior.

<details style="display: none;">
  <summary></summary>
  [TOC]
</details>

## Managed application focus

Focus policy applies to managed Steam launches. macOS activates the
running game application. Manual applications and Desktop launches do not
start automatic focus. A pending focus session is cancelled when its game
session ends. Window discovery lasts at most the greater of 180 seconds and
`app_focus_timeout_secs`. Each newly eligible game window opens a focus window
of the configured duration, capped by that discovery limit. A repeated window
observation does not extend it. After a focus window expires, discovery can wait
for a replacement window without activating the stale window. Only confirmed
foreground activations consume the focus count; new windows never replenish it.
`app_focus_exit_on_first` and an exhausted count still stop focus immediately.

### app_focus_attempts

Number of confirmed focus applications after launch, from 0 to 100. Default:
`3`. Set to `0` to disable automatic focus.

### app_focus_timeout_secs

Focus window in seconds after a newly eligible game window appears, from 0 to
300. Default: `15`. Set to `0` to disable automatic focus. The total discovery
limit is the greater of 180 seconds and this value; a window appearing near that
limit receives only the remaining time.

### app_focus_exit_on_first

Stop after the first confirmed foreground activation. Default: `false`.

The previous `playnite_focus_attempts`, `playnite_focus_timeout_secs` and
`playnite_focus_exit_on_first` keys remain readable aliases. Explicit shared
keys take precedence. The web interface removes the corresponding old key
when saving a shared focus setting, including resetting it to its default.

### hardware_metrics

Allow enabled paired streaming clients to request hardware metrics v1 during their own running video stream. Default: `disabled`. This disclosure setting is independent of admin realtime stats. Requires a client that implements the overlay protocol; the host does not render an overlay. See [Hardware metrics](hardware-metrics.md).

### hardware_metrics_interval

Minimum time between completed client hardware samples in milliseconds. Default: `1000`; range: `500`–`10000`. Samples are collected on request and shared between clients. Enabling the setting alone does not poll hardware.

### packetsize

Optional maximum negotiated video packet size in bytes. `0` (default) disables the override; valid nonzero values are `200` through `65535`. It only lowers the packet size requested by the client, never raises it. Use a smaller value for low-MTU routes where fragmentation is a problem. Smaller packets increase header and FEC overhead, so reduce the requested bitrate if necessary.
