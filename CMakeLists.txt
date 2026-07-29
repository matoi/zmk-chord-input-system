target_include_directories(app PRIVATE include)

if ((NOT CONFIG_ZMK_SPLIT) OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
  target_sources_ifdef(
    CONFIG_ZMK_CHORDIS_CORE app PRIVATE
    behaviors/chordis_passthrough_state.c
    behaviors/chordis_release_retry.c
  )
  if (CONFIG_ZMK_BEHAVIOR_CHORDIS OR
      CONFIG_ZMK_BEHAVIOR_CHORDIS_PASSTHROUGH OR
      CONFIG_ZMK_BEHAVIOR_CHORDIS_PASSTHROUGH_WORD)
    target_sources(app PRIVATE behaviors/chordis_engine.c)
  endif()
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS app PRIVATE
    behaviors/behavior_cdis.c
    behaviors/behavior_cdis_kana.c
    behaviors/behavior_cdis_thumb.c
    behaviors/behavior_cdis_toggle.c
    behaviors/chordis_char_combo.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_PASSTHROUGH app PRIVATE
    behaviors/behavior_cdis_passthrough.c
  )
  target_sources_ifdef(
    CONFIG_ZMK_BEHAVIOR_CHORDIS_PASSTHROUGH_WORD app PRIVATE
    behaviors/behavior_cdis_passthrough_word.c
  )
endif()
