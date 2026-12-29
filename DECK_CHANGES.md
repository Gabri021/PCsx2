# Changes in PCSX2 Deck

Undo a change with `git revert <commit>`, then rebuild. The commits with a number are older than this repository, here they're
all part of the first one.

| Commit | Change | Can be turned off without rebuilding? |
|---|---|---|
| df61e26 | Maps the first gamepad to player 1 automatically | Any mapping you change yourself is kept |
| a6cb6c5 | Own settings folder (`~/.config/PCSX2-Deck`) | No |
| d3bf93d | Select + Start opens the PCSX2 menu | Settings > Controllers > Hotkeys > Open Pause Menu |
| 6139c70 | Whole emulator compiled for modern CPUs, tuned for the Deck | Build with `DISABLE_ADVANCE_SIMD=ON` |
| dce12b7 | Speed Boost in the PCSX2 menu, per game, off by default | Set it to Off |
| 2f1941c | Slowdown hint and log entry | Settings > On-Screen Display > Show Slowdown Hint |
| 6dc4cdd | Opens the controller menu automatically in Gaming Mode | No |
| 658651b | Auto option for Speed Boost, off by default | Set Speed Boost to Off, or Settings > Emulation > Automatic Speed Boost |
| 3b6c50b | Auto reacts within about a second and goes straight to stronger steps, new Maximum level | Same as above |
| dbb039c | Auto notices when the processor and graphics chip wait for each other, and shortens or skips the waiting (can hide some effects) | Same as above |
| cd65cd3 | The cancel button closes messages, and something is always marked when a menu opens | No |
| b1c3ba7 | Waves look: moving silk behind the menu, games as cases with a picture made of waves, starts at the game list | Waves: Settings > Interface > Moving Waves. Cases: Game list settings > Default View. Start screen: Settings > Interface > Default To Game List |
| bc8f191 | Two more looks for the game list: Blue Towers (opened case above glass towers) and Floating Disc (disc in a ring of silk and lights) | Settings > Interface > Menu Look, or Menu > Change Look in the game list. Wave Picture is the one from before |
| b97a84a | Menus opened with X can be used again, B goes back one step at a time in the saved states | No (fault fixed) |
| f840384 | Choosing a game asks: Start Game, Load State, or Continue Where I Stopped | Settings > Interface > Ask How To Start A Game |
| 383aede | The in-game menu, its settings and the saved states have the blue colors of the waves, with any theme. Shorter Speed Boost texts | Settings > Interface > Moving Waves (turns off the whole look) |
| ff10eb3, 1c841d1 | Startup animation: the name PCSX2 made of silk, about 3 seconds, any button skips it | Settings > Interface > Startup Animation |
| a938cef | Black screen instead of a short flash of the desktop window when starting in full screen | No, but it can be undone on its own |
| 07be659 | Startup sound: plays a sound file of yours, and the animation moves to it. No sound is included | Settings > Interface > Startup Sound > No Sound |
| bf9d951 | The startup animation and its sound wait 2.5 seconds, because Steam's loading screen covers the beginning | Settings > Interface > Startup Delay > None |
| df189fa | R2 works as its own button in the menus (it counted as L2), and L2/R2 need to be pulled halfway | No (fault fixed) |
| 8296f2d | Game Library, Start Game, Settings and Exit in a bar at the top of one screen, L1/R1 switch between them with a small animation. L2/R2 pick a light or move through the settings icons. B in the library opens the Exit page | Settings > Interface > Everything On One Screen |
| 445a49d | Every PS2 game says PS2 on its case, also the ones on CD | No |
| 6059a00 | Cases glide slowly in the game list, the selected one is 15% bigger. Quick while a direction is held | No |
| 8144c24 | Battery next to the clock in all menus | No, it's hidden without a battery |
| 4b51502 | Battery in the corner while playing | Settings > On-Screen Display > Show Battery |
| ce496de | What moves behind the menu is a bit blurry | Settings > Interface > Background Blur > Off |
| d17104c | Switching between games takes 0.3 seconds instead of 0.5 | No, but it can be undone on its own |
| 6982bf4 | Lists always glide to the selected item, also past the edge and in small windows. Letters aren't cut off while a page slides in | No |
| 31cd273 | Quiet sounds in the menus (own sounds, no recordings) | Settings > Interface > Menu Sounds, and Menu Sound Volume |
| e07b0dc | Played time with hours and minutes, saved every 3 minutes while playing | No |
| ad226ef | 5 manual and 5 automatic saves for each game. Saves by itself every 5 minutes and when a game is closed. Older saves in slots 6 to 10 can still be loaded | Settings > Interface > Automatic Saves > Off |
| 81b92bc | The last played game is on top, and one button goes on with its newest save | Settings > Interface > Continue Right Away |
| 5b07d46 | Quick Settings in the pause menu: volume, brightness, picture shape and sharpness of this game | Quick Settings > Reset To Normal undoes the values |
| f5e99ca | Best Speed, Balanced or Best Picture for each game | Speed Or Picture > My Own Settings |
| b6b61f9 | Fix: the battery was never shown on a real Deck | No, it repairs 8144c24 and 4b51502 |
| 2c7841d | Background blur in percent, with a slider and the menu visible behind it | Yes: Settings > Interface > Background Blur, 0% |
| e932ba5 | Size, opacity, color and position for the battery, the numbers and the messages, seen while changing them | Yes: Settings > On-Screen Display, 100% and White look like before (battery: 70%) |
| 1649af1 | Covers without typing: find it, choose a picture, remove it, find all missing ones | Nothing happens by itself. The old window is at Menu > Download Covers > Use Another Website |
| `d7ab005` | Background Blur starts at almost nothing and grows evenly, and never touches the picture of the selected game | Yes, *Settings > Interface > Background Blur* at 0% |
| `fc8bcdf` | Lighter game cases: dark glass, lit from below in the color of the game; the selected one shows a hint of its cover | No |
| `751bed8` | Nine looks for the battery, orange when it's almost empty and green while charging | Yes, *Settings > On-Screen Display > Battery Look*, "Outline" is the old one |
| `feature/browser` | Browser on the home page (Open Browser, Downloads, Download Folder): tabs, bookmarks, history, downloads in the background. It's a program of its own (`pcsx2-browser`) that only runs while it's open or downloading, and gives way to games. Also in the menu Tools on the desktop | It never starts by itself. Settings > Interface > Pause Downloads While Playing. Left out completely with `-DENABLE_BROWSER=OFF` |
| `feature/browser` | Fix: after opening a folder with fewer entries in the file selector, nothing was marked and the controller was stuck | No (fault fixed) |

## Work by others

The silk ribbons and the frosted glass in `pcsx2/ImGui/FullscreenUI_Waves.cpp` are based on
[typefever](https://github.com/folgue02/typefever) by Folgue02, used with permission. The permission is kept in
`docs/permissions/typefever.md`.

The lettering is M PLUS 1p, under the SIL Open Font License (`bin/resources/fonts/MPLUS1p-license`).
