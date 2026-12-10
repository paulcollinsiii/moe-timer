cmake_minimum_required(VERSION 3.16)
project(magtag_host_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
enable_testing()

add_library(unity STATIC unity/unity.c)
target_include_directories(unity PUBLIC unity)

# Each suite is a single-TU test program: it #includes the source under
# test and its mocks directly, so no project sources are compiled here.
# Optional keyword arguments for suites that need more than the defaults:
#   EXTRA_SRCS      additional sources (e.g. vendored cJSON)
#   EXTRA_INCLUDES  additional include directories
#   EXTRA_DEFS      additional compile definitions
#   EXTRA_LIBS      additional link libraries
#   TARGET          target/test name when the same suite is registered a
#                   second time with different EXTRA_DEFS (default: the suite)
function(add_host_test name)
  cmake_parse_arguments(HT "" "TARGET" "EXTRA_SRCS;EXTRA_INCLUDES;EXTRA_DEFS;EXTRA_LIBS" ${ARGN})
  if(NOT HT_TARGET)
    set(HT_TARGET ${name})
  endif()
  add_executable(${HT_TARGET} ${name}/${name}.c ${HT_EXTRA_SRCS})
  target_include_directories(${HT_TARGET} PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/mocks
      ${CMAKE_CURRENT_SOURCE_DIR}/../include
      ${HT_EXTRA_INCLUDES})
  target_compile_definitions(${HT_TARGET} PRIVATE NATIVE ${HT_EXTRA_DEFS})
  # Sanitizers give the negative-input tests (corrupt snapshots, malformed
  # NVS blobs) real teeth: an out-of-bounds read fails the suite instead of
  # silently returning garbage.
  target_compile_options(${HT_TARGET} PRIVATE
      -include ${CMAKE_CURRENT_SOURCE_DIR}/mocks/esp_compat.h
      -Wall -Wextra
      -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(${HT_TARGET} PRIVATE -fsanitize=address,undefined)
  target_link_libraries(${HT_TARGET} unity ${HT_EXTRA_LIBS})
  add_test(NAME ${HT_TARGET} COMMAND ${HT_TARGET})
endfunction()

# ---- display golden-render suite: real LVGL compiled for the host ----
file(GLOB_RECURSE LVGL_SRCS CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/lvgl__lvgl/src/*.c)
# The generated UI fonts (main/fonts/) live in this library: LVGL's default
# font is ui_font_term_12 (mocks/lv_conf_host.h), so LVGL itself references
# them. lv_font_conv's output includes "lvgl/lvgl.h" unless told lvgl.h is on
# the include path directly. The glob picks up every main/fonts/*.c; the
# firmware lists the same files by name in UI_FONT_SRCS in main/CMakeLists.txt
# (a glob is not allowed there), so adding a face means editing that list too.
file(GLOB UI_FONT_SRCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../main/fonts/*.c)
set_source_files_properties(${UI_FONT_SRCS} PROPERTIES COMPILE_DEFINITIONS LV_LVGL_H_INCLUDE_SIMPLE)
add_library(lvgl_host STATIC ${LVGL_SRCS} ${UI_FONT_SRCS})
target_include_directories(lvgl_host PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../managed_components/lvgl__lvgl)
target_compile_definitions(lvgl_host PUBLIC
    LV_CONF_PATH="${CMAKE_CURRENT_SOURCE_DIR}/mocks/lv_conf_host.h")

# Carries qr_render.c (the setup screen's QR module matrix) and the vendored
# qrcodegen it wraps: display_screens.c's QR drawing calls straight into it,
# the same way it calls display_layout.c's pure helpers. Also carries
# sprite.c and the committed sprite_data.c (generated from the TEMPLATES in
# tools/sprites; never from a private sprites.local/): the four lock-screen
# art slots are painted from them.
add_host_test(test_display_render
    EXTRA_DEFS GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test_display_render/golden"
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../main/qr_render.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../main/sprite.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../main/sprite_data.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../lib/qrcodegen/qrcodegen.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/qrcodegen
    EXTRA_LIBS lvgl_host m)

add_host_test(test_ui_fonts
    EXTRA_DEFS SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
    EXTRA_LIBS lvgl_host m)

add_host_test(test_sprite)
add_host_test(test_sprite_pick)
add_host_test(test_timer)
add_host_test(test_button_actions)
add_host_test(test_schedule)
add_host_test(test_nvs_config)
add_host_test(test_display)
# The same suite again at N = 7, NOT the Kconfig default of 10: the first
# target runs on the header's fallback, so a display_refresh_plan() that passed
# a literal 10 instead of the macro would stay green there. Here it fails. The
# suite touches no golden files, so the two targets share nothing. Skipped when
# the build already forces N with -DCMAKE_C_FLAGS=-DCONFIG_MAGTAG_FULL_REFRESH_
# EVERY_N=..., which would otherwise redefine it; that run is its own N.
if(NOT CMAKE_C_FLAGS MATCHES "CONFIG_MAGTAG_FULL_REFRESH_EVERY_N")
  add_host_test(test_display
      TARGET test_display_every_7
      EXTRA_DEFS CONFIG_MAGTAG_FULL_REFRESH_EVERY_N=7)
endif()
add_host_test(test_ssd1680)
add_host_test(test_battery)
add_host_test(test_quiet_hours)
add_host_test(test_chores)
add_host_test(test_chore_store)
add_host_test(test_bedtime)
add_host_test(test_sleep_plan)
add_host_test(test_alarm_sched
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../main/config_validate.c) # config_is_hex_color
add_host_test(test_alarm_ring)
add_host_test(test_alarm_event)
add_host_test(test_alarm_card
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../main/config_validate.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON)
add_host_test(test_batt_night)
add_host_test(test_alarm_ramp EXTRA_LIBS m) # the LED breath is a cosine
add_host_test(test_lock_gate)
add_host_test(test_buttons_policy)
add_host_test(test_button_latch)
add_host_test(test_wake_policy)
add_host_test(test_setup_trigger)
# WiFi + MQTT provisioning plan: the QR module matrix behind the setup
# screen. Carries the vendored qrcodegen as a separate TU (EXTRA_SRCS,
# same convention as cJSON) since it is linked rather than inlined.
add_host_test(test_qr_render
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/qrcodegen/qrcodegen.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/qrcodegen)
# The chore-ack knobs are built at values that are NOT the Kconfig defaults, so
# a literal left at a call site fails the suite instead of passing every
# relative assertion.
#
# 610 FOR THE QUIET WINDOW (default 1200): not a multiple of the 50 ms poll (so
# the idle-window clamp takes a 10 ms last step and is load bearing), and not
# a divisor of the 1725 budget (1725 = 2 x 610 + 505), so a burst that spends
# the budget across several windows ends on a clamped partial window rather
# than on a window boundary where the two bounds would coincide.
#
# CONFIG_MAGTAG_CHORE_ACK_BURST_MS is here for the same reason and NOT the
# Kconfig default either: wake_flow.c reads it with no #ifndef fallback (see
# the alerts.c note below for why that is the safer way round), so this is the
# only place the host build gets a value.
#
# 1725 IS CHOSEN TO BE INDIVISIBLE BY THE 50 ms POLL QUANTUM, and that is the
# whole of why it is not a round number. The coalescing loop clamps its final
# step so the burst stops exactly ON the budget rather than one poll past it,
# and at any budget the poll divides, that clamp is a branch NO case can fail
# -- review deleted it and the entire suite still passed. 1725 makes the last
# step a 25 ms one, so the clamp is load bearing and its deletion shows up as
# a 25 ms overshoot in the bound case's delay total. Neither is it a multiple
# of the 610 above, for the same reason one step up: the idle window's own
# clamp is pinned by the 610 not dividing by 50.
#
# CONFIG_MAGTAG_MAX_AWAKE_SEC is here only because wake_flow.c's worst-case
# gesture _Static_assert reads it (M2-T15 fix pass), with no #ifndef fallback
# for the same reason as the burst budget. 180 is the Kconfig default and
# nothing in the suite measures against it; the assert just has to compile.
add_host_test(test_wake_flow
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../main/config_validate.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c # alarm_card.c's parse
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
    EXTRA_DEFS CONFIG_MAGTAG_CHORE_PAINT_QUIET_MS=610
               CONFIG_MAGTAG_CHORE_ACK_BURST_MS=1725
               CONFIG_MAGTAG_SWAP_COUNT_QUIET_MS=410
               CONFIG_MAGTAG_SWAP_COUNT_BUDGET_MS=1750
               CONFIG_MAGTAG_MAX_AWAKE_SEC=180
               CONFIG_MAGTAG_EXPIRY_ALARM_CYCLES=5
               CONFIG_MAGTAG_BREAK_ALARM_CYCLES=3)
add_host_test(test_status_led)
# alerts.c reads two alarm-length Kconfig ints (and the awake budget, which the
# alarm ring's failsafe extension adds to its cap; test_alerts asserts on it)
# straight out of sdkconfig.h,
# which the host build has no equivalent of. Supplied here rather than as
# #ifndef fallbacks inside alerts.c, so a renamed or dropped Kconfig symbol
# still breaks the firmware build loudly instead of silently compiling
# against a default. The values below merely happened to match
# Kconfig.projbuild's defaults when written and nothing keeps them in step
# — that is deliberate and harmless, because no test asserts on either
# value (the locate pattern's poll cap is a literal); they exist only to
# make the two pattern initialisers compile. The awake budget is the exception:
# the alarm ring's extension test reads it back, so it is the Kconfig default.
add_host_test(test_alerts
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../main/alarm_ramp.c
    EXTRA_LIBS m
    EXTRA_DEFS CONFIG_MAGTAG_EXPIRY_ALARM_CYCLES=5 CONFIG_MAGTAG_BREAK_ALARM_CYCLES=3
               CONFIG_MAGTAG_MAX_AWAKE_SEC=180)
add_host_test(test_config_cache)
add_host_test(test_timer_persist)
add_host_test(test_time_util)
add_host_test(test_mock_hal_time)
add_host_test(test_net_apply)
add_host_test(test_app_state)
add_host_test(test_stats_json)
# BUG-14: the day-scoped decisions of an HA window, lifted out of
# mqtt_ha.c (which needs esp-mqtt) so they carry tests; compiled beside
# the real act payload builder.
add_host_test(test_ha_day_cmds)
# The panic breadcrumb. Only the PURE half of panic_diag.c compiles under
# NATIVE (the RTC/NVS/FreeRTOS half is behind the fence), which is the
# half that carries every rule: the phase table, the slot map, the label,
# the magic+checksum guard that stops an uninitialised cold-boot record
# being published as evidence, and the record state machine.
add_host_test(test_panic_diag)
add_host_test(test_mqtt_topics)
add_host_test(test_mqtt_rx)
add_host_test(test_config_validate)
# The one decision inside the OTA driver that needs no radio: whether a
# Location header may be followed. It compiles config_validate.c beside
# ota_url.c so the https rule under test is the real one, not a restatement.
add_host_test(test_ota_url)
# Carries cJSON for the JSON parse entry point; config_validate.c for the
# real config_is_mqtt_uri rather than a restatement (same reason as
# test_ota_url, above).
add_host_test(test_mqtt_form
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON)
# WiFi + MQTT provisioning plan: the setup session. Carries cJSON and
# config_validate.c for the same reason test_mqtt_form does — mqtt_form.c
# composes with both, and this suite drives the real mqtt_form_error_str() /
# mqtt_form_html_escape() rather than a restatement of either. Also carries
# qr_render.c and the vendored qrcodegen (same EXTRA_SRCS as
# test_display_render) so this suite can assert the real device payload
# (device_id()'s fixed-width SSID) actually encodes, not merely that the
# pure payload builder produces a string of the right shape.
add_host_test(test_setup_session
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../main/qr_render.c
               ${CMAKE_CURRENT_SOURCE_DIR}/../lib/qrcodegen/qrcodegen.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
                   ${CMAKE_CURRENT_SOURCE_DIR}/../lib/qrcodegen)
# The captive portal's DNS answer builder: pure bytes in, bytes out.
add_host_test(test_dns_reply)
# m: tones.c sine LUT. cJSON: the per-group state test parses each group's
# document to prove it holds exactly its own keys.
add_host_test(test_ha_config EXTRA_LIBS m
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON)
add_host_test(test_tones EXTRA_LIBS m)
add_host_test(test_wav_header)

# ---- suites that parse JSON compile the vendored cJSON for the host ----
add_host_test(test_config_apply
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
    EXTRA_LIBS m)
add_host_test(test_cmd_apply
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
    EXTRA_LIBS m)
# BUG-8. The ONLY suite that host-compiles main/timer_defs.c, which is what
# lets timer_defs_install() be tested rather than transcribed (the entry's
# repro had to copy it). It carries cJSON because the regression needs the
# real config_apply() on the other side of the boot.
add_host_test(test_timer_defs
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
    EXTRA_LIBS m)
add_host_test(test_ota_policy
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
    EXTRA_LIBS m)
# The decisions that were buried in the OTA driver: esp-tls vs socket
# classification, image-vs-transport errors, the fallback-fact rule and
# manifest completeness. It carries ota_policy.c (and therefore cJSON)
# because the fallback rule's guarantee is stated in terms of
# ota_policy_reason, and asserting it against the real classifier rather
# than a restatement is the whole point.
add_host_test(test_ota_facts
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
    EXTRA_LIBS m)
# The flow suite carries cJSON for the same reason: it runs the REAL
# ota_policy under the sequencing rather than a mock of it, so the
# decisions driving the order are the ones the firmware will make.
add_host_test(test_ota_flow
    EXTRA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON/cJSON.c
    EXTRA_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
    EXTRA_LIBS m)

# ---- the one suite that is not C, and why ----
#
# tools/check_slot_size.py is the build-size guard wired into the project
# root CMakeLists.txt. It is a build-system tool, not firmware: add_host_test
# cannot build it and Unity cannot call it. The alternative -- exercising the
# guard only by building the firmware -- can never reach its failure branch,
# because tripping it for real would mean growing the image by tens of KB.
# So it is registered directly with add_test() and driven by unittest, which
# ships with the Python the ESP-IDF toolchain already requires.
#
# It stays in the same ctest sweep as the C suites on purpose: a guard whose
# tests live somewhere separate is a guard whose tests stop being run.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME test_check_slot_size
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/test_check_slot_size/test_check_slot_size.py)

# tools/check_stock_fonts.py is the sibling guard (no lv_font_montserrat or
# lv_font_unscii symbol in the linked image), tested the same way and for the
# same reason: its failing case needs a map the real build cannot produce.
add_test(NAME test_check_stock_fonts
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/test_check_stock_fonts/test_check_stock_fonts.py)

# scripts/check-log-args.py is the HAZ-1 gate: no function call inside an
# ESP_LOGx argument list, because ESP_LOGx wraps its arguments in a
# compile-time level guard and a call left there stops executing once the
# level is compiled out. Same reasoning as the guard above for why it is
# Python and why it is registered here: it is a pre-commit tool, not
# firmware, and a gate whose tests live somewhere separate is a gate whose
# tests stop being run. It shipped with two silent holes that review found
# and no test could have missed -- which is why it has one now.
add_test(NAME test_check_log_args
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/test_check_log_args/test_check_log_args.py)

# scripts/check-status-led-wrapper.py is the chore-gate gate: exactly one raw
# status_led_show_timer_state() call in wake_flow.c, because that function
# writes the pixel the chore checklist puts its gate on and the file funnels
# all thirteen of its status paints through one wrapper to keep them apart.
# Python and registered here for the same two reasons as the two above. It
# exists because review reverted each of the twelve sites it then had in turn and TEN
# survived the entire host suite -- so the thing this file is really testing
# is a gate that was added after a near miss, which is exactly the kind that
# needs its own tests.
add_test(NAME test_check_status_led_wrapper
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/test_check_status_led_wrapper/test_check_status_led_wrapper.py)

# Every `void test_*(void)` under test/test_*/ must be passed to RUN_TEST in
# its own suite. An unregistered test compiles and asserts nothing; one was
# found on this tree only because a mutant it should have killed survived.
add_test(NAME test_tests_registered
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/test_tests_registered/test_tests_registered.py)

# tools/gen_ha_dashboard.py prints the HA dashboard, its automation and the
# setup steps. Unlike the tools above it needs libraries (pyyaml; paho-mqtt
# for --mqtt), declared in its PEP 723 header and supplied by uv, never
# hand-rolled -- so its suite runs under uv as well. A missing uv FAILS the
# test instead of dropping it: the suite's coverage check is what stops a
# new firmware entity from going missing on the dashboard, and a skipped
# check is one nobody notices is gone.
# A cold uv cache needs the network once, to fetch the script's dependencies.
find_program(UV_EXECUTABLE uv HINTS $ENV{HOME}/.local/bin)
if(UV_EXECUTABLE)
  add_test(NAME test_gen_ha_dashboard
           COMMAND ${UV_EXECUTABLE} run --no-project --with pyyaml python3
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_gen_ha_dashboard/test_gen_ha_dashboard.py)
  set_tests_properties(test_gen_ha_dashboard PROPERTIES ENVIRONMENT "UV=${UV_EXECUTABLE}")
else()
  message(WARNING "uv not found: test_gen_ha_dashboard will FAIL. Install uv (~/.local/bin/uv).")
  add_test(NAME test_gen_ha_dashboard
           COMMAND sh -c "echo 'test_gen_ha_dashboard: uv not found; install uv (https://docs.astral.sh/uv/) and re-run cmake' >&2; exit 1")
endif()

# tools/gen_sprites.py turns tools/sprites/*.png into main/sprite_data.c (the
# four lock-screen art slots) and --check fails when the committed C is
# stale; its --override-dir merge is tested here too. Its
# suite round-trips the PNG through the encoder and compares against the
# committed data, so it needs pillow, supplied by uv like the dashboard
# generator's pyyaml. A missing uv FAILS the test instead of dropping it:
# a skipped check is how an edited PNG ships with the old art in flash.
if(UV_EXECUTABLE)
  add_test(NAME test_gen_sprites
           COMMAND ${UV_EXECUTABLE} run --no-project --with pillow python3
                   ${CMAKE_CURRENT_SOURCE_DIR}/test_gen_sprites/test_gen_sprites.py)
else()
  message(WARNING "uv not found: test_gen_sprites will FAIL. Install uv (~/.local/bin/uv).")
  add_test(NAME test_gen_sprites
           COMMAND sh -c "echo 'test_gen_sprites: uv not found; install uv (https://docs.astral.sh/uv/) and re-run cmake' >&2; exit 1")
endif()
