target_include_directories(app PRIVATE include)

set(CHORDIS_GUARDED_SOURCES
  behaviors/chordis_passthrough_state.c
  behaviors/chordis_release_retry.c
  behaviors/chordis_sources.c
  behaviors/chordis_state.c
  behaviors/chordis_engine.c
  behaviors/behavior_cdis.c
  behaviors/behavior_cdis_kana.c
  behaviors/behavior_cdis_thumb.c
  behaviors/chordis_char_combo.c
  behaviors/behavior_cdis_source.c
  behaviors/behavior_cdis_layer.c
  behaviors/behavior_cdis_profile.c
  behaviors/behavior_cdis_passthrough.c
  behaviors/behavior_cdis_passthrough_hold.c
  behaviors/behavior_cdis_passthrough_word.c
  behaviors/chordis_host_sync.c
  behaviors/chordis_host_sync_hid.c
  behaviors/chordis_timing_trace.c
)

# Enforce tight per-function stack limits on Chordis module sources only
# (without affecting ZMK/Zephyr core files). Zephyr's main thread stack
# defaults to 1024 B and sysworkq to 2048 B. TARGET_DIRECTORY app is required
# because the `app` target is defined in ZMK's top-level CMake directory.
# Note: -Wvla is enforced in host tests instead of here because ZMK's own
# drivers/behavior.h uses C99 VLA parameter notation; GCC's -Werror=stack-usage
# still rejects any real stack VLA or alloca() as unbounded stack usage.
set(CHORDIS_LINT_FLAGS)
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  list(APPEND CHORDIS_LINT_FLAGS -Werror=stack-usage=256)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
  list(APPEND CHORDIS_LINT_FLAGS -Wframe-larger-than=256 -Werror=frame-larger-than)
endif()
if(CHORDIS_LINT_FLAGS)
  set_source_files_properties(${CHORDIS_GUARDED_SOURCES}
    TARGET_DIRECTORY app
    PROPERTIES COMPILE_OPTIONS "${CHORDIS_LINT_FLAGS}"
  )
endif()

if ((NOT CONFIG_ZMK_SPLIT) OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
  target_sources_ifdef(
    CONFIG_ZMK_CHORDIS_CORE app PRIVATE
    behaviors/chordis_passthrough_state.c
    behaviors/chordis_release_retry.c
    behaviors/chordis_sources.c
    behaviors/chordis_state.c
    behaviors/chordis_engine.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS app PRIVATE
    behaviors/behavior_cdis.c
    behaviors/behavior_cdis_kana.c
    behaviors/behavior_cdis_thumb.c
    behaviors/chordis_char_combo.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_SOURCE app PRIVATE
    behaviors/behavior_cdis_source.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_LAYER app PRIVATE
    behaviors/behavior_cdis_layer.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_PROFILE app PRIVATE
    behaviors/behavior_cdis_profile.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_PASSTHROUGH app PRIVATE
    behaviors/behavior_cdis_passthrough.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_PASSTHROUGH_HOLD app PRIVATE
    behaviors/behavior_cdis_passthrough_hold.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_PASSTHROUGH_WORD app PRIVATE
    behaviors/behavior_cdis_passthrough_word.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_CHORDIS_HOST_SYNC app PRIVATE
    behaviors/chordis_host_sync.c
    behaviors/chordis_host_sync_hid.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_CHORDIS_TIMING_TRACE app PRIVATE
    behaviors/chordis_timing_trace.c
  )
endif()
