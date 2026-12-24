add_executable(opencim-tests
  main.cpp
  test_archive.cpp
  test_audio.cpp
  test_company.cpp
  test_campaign.cpp
  test_firefighters.cpp
  test_formats.cpp
  test_game.cpp
  test_installation.cpp
  test_script.cpp
  test_simulation.cpp
  test_steam.cpp
  test_transit.cpp
  test_tram_roads.cpp
  test_ui.cpp
  test_water.cpp
  test_conflicts.cpp)
target_link_libraries(opencim-tests PRIVATE opencim_engine opencim_audio opencim_warnings doctest::doctest)

# Synthetic data only: runs anywhere.
add_test(NAME unit COMMAND opencim-tests --test-suite-exclude=installation)
# Needs a real copy of the game, reported as skipped without one.
add_test(NAME installation COMMAND opencim-tests --test-suite=installation)
option(OPENCIM_REQUIRE_INSTALLATION "Fail on missing game or extension fixtures" OFF)
if(OPENCIM_REQUIRE_INSTALLATION)
  set_tests_properties(installation PROPERTIES FAIL_REGULAR_EXPRESSION "SKIPPED:")
else()
  set_tests_properties(installation PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED: game not installed")
endif()
