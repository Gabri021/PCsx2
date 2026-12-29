# The built-in browser. It's only linked to Qt and SDL, not to the rest of PCSX2.
set(CMAKE_AUTOMOC ON)

add_library(pcsx2-browser-base STATIC
	Address.cpp
	Address.h
	Downloads.cpp
	Downloads.h
	Store.cpp
	Store.h
)
target_link_libraries(pcsx2-browser-base PUBLIC Qt6::Core Qt6::WebEngineCore)

add_executable(pcsx2-browser
	BrowserWindow.cpp
	BrowserWindow.h
	Gamepad.cpp
	Gamepad.h
	HostLink.cpp
	HostLink.h
	Keyboard.cpp
	Keyboard.h
	Main.cpp
	Overlays.cpp
	Overlays.h
	PadControl.cpp
	PadControl.h
	Priority.cpp
	Priority.h
	SidePanel.cpp
	SidePanel.h
	StartPage.cpp
	StartPage.h
	Style.cpp
	Style.h
	WebView.cpp
	WebView.h
)
target_link_libraries(pcsx2-browser PRIVATE
	pcsx2-browser-base
	Qt6::Gui
	Qt6::GuiPrivate
	Qt6::Network
	Qt6::Widgets
	Qt6::WebEngineCore
	Qt6::WebEngineWidgets
	SDL3::SDL3
)

foreach(target pcsx2-browser-base pcsx2-browser)
	target_compile_features(${target} PUBLIC cxx_std_20)
	target_compile_definitions(${target} PRIVATE QT_NO_EXCEPTIONS)
	target_compile_options(${target} PRIVATE -Wall -Wextra)
endforeach()

if(ENABLE_TESTS)
	# Not a part of core_test, because that one doesn't know Qt.
	add_executable(browser_test EXCLUDE_FROM_ALL tests/browser_tests.cpp)
	target_link_libraries(browser_test PRIVATE pcsx2-browser-base gtest)
	target_include_directories(browser_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_compile_features(browser_test PRIVATE cxx_std_20)
endif()
