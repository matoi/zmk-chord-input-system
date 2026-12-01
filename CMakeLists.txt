target_include_directories(app PRIVATE include)

if ((NOT CONFIG_ZMK_SPLIT) OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
  target_sources_ifdef(
    CONFIG_ZMK_CHORDIS_CORE app PRIVATE
    behaviors/chordis_passthrough_state.c
    behaviors/chordis_release_retry.c
    behaviors/chordis_sources.c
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
endif()
