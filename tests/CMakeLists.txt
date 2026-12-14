include(CTest)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)

set(LMMS_TESTS
	src/core/AceMusicClientTest.cpp
	src/core/AceMusicServiceTest.cpp
	src/core/AiDataTest.cpp
	src/core/AiJobRecordsTest.cpp
	src/core/AiSidecarClientTest.cpp
	src/core/ArrayVectorTest.cpp
	src/core/AudioAnalysisTest.cpp
	src/core/AudioBufferTest.cpp
	src/core/AudioEngineTeardownTest.cpp
	src/core/AudioToMidiProgressWindowTest.cpp
	src/core/AutomatableModelTest.cpp
	src/core/BandEnergyTest.cpp
	src/core/ControlCatalogTest.cpp
	src/core/CopilotClientTest.cpp
	src/core/CopilotContextTest.cpp
	src/core/DetectClipKeyTest.cpp
	src/core/DetectKeyWindowTest.cpp
	src/core/DetectSampleKeyWindowTest.cpp
	src/core/DetectTempoWindowTest.cpp
	src/core/EstimateKeyFromAudioTest.cpp
	src/core/EstimateKeyTest.cpp
	src/core/EstimatePitchTrackTest.cpp
	src/core/EstimateTempoTest.cpp
	src/core/GenerateMusicWindowTest.cpp
	src/core/Loudness1770Test.cpp
	src/core/MathTest.cpp
	src/core/MidiFileReaderTest.cpp
	src/core/MixAnalysisTest.cpp
	src/core/MixerCreateChannelTest.cpp
	src/core/NoteImportTest.cpp
	src/core/NotesFromPitchTrackTest.cpp
	src/core/NoteVelocitiesFromLoudnessTest.cpp
	src/core/PitchBendCurvesTest.cpp
	src/core/ProjectDiffTest.cpp
	src/core/ProjectSummaryTest.cpp
	src/core/ProjectVersionTest.cpp
	src/core/QuantizeMidiNotesTest.cpp
	src/core/QuantizeNotesTest.cpp
	src/core/ReduceNoiseTest.cpp
	src/core/RelativePathsTest.cpp
	src/core/RemoveNoiseWindowTest.cpp
	src/core/SampleDescriptorTest.cpp
	src/core/SampleIndexTest.cpp
	src/core/SampleTrackExportTest.cpp
	src/core/SidecarProgressWindowTest.cpp
	src/core/SimilarSamplesWindowTest.cpp
	src/core/SingToNotesWindowTest.cpp
	src/core/SongLoadTest.cpp
	src/core/SplitAndTranscribeWindowTest.cpp
	src/core/StemBundleTest.cpp
	src/core/StemImportTest.cpp
	src/core/StemIntegrityTest.cpp
	src/core/StemResidualTest.cpp
	src/core/StemSplitJobTest.cpp
	src/core/StemSplitProgressWindowTest.cpp
	src/core/TimelineTest.cpp
	src/core/TranscribeJobTest.cpp
	src/tracks/AutomationTrackTest.cpp
)

foreach(LMMS_TEST_SRC IN LISTS LMMS_TESTS)
	# TODO CMake 3.20: Use cmake_path
	get_filename_component(LMMS_TEST_NAME ${LMMS_TEST_SRC} NAME_WE)

	add_executable(${LMMS_TEST_NAME} ${LMMS_TEST_SRC})
	add_test(NAME ${LMMS_TEST_NAME} COMMAND ${LMMS_TEST_NAME})

	# A plugin resolves its lmms symbols in the executable it is loaded into,
	# so a test that loads a plugin needs the same symbol export the lmms
	# executable has (src/CMakeLists.txt gives it exactly this).
	set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)

	# TODO CMake 3.12: Propagate usage requirements by linking to lmmsobjs
	target_include_directories(${LMMS_TEST_NAME} PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)

	target_static_libraries("${LMMS_TEST_NAME}" PRIVATE lmmsobjs)
	target_link_libraries(${LMMS_TEST_NAME} PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)

	target_compile_features(${LMMS_TEST_NAME} PRIVATE cxx_std_20)
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE LMMS_TESTING)
endforeach()
