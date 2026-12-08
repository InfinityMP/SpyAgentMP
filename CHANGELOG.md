# Changelog

## GoldeneyeMP v1.1.1

Your own aim and movement are smooth again in online matches, however far away the other players are.

### Fixed
- Aiming and walking stuttered on your own screen in online matches against distant players. Every time the game corrected a wrong guess about another player, it also threw away the mouse movement and button presses you had made since the last frame, so your view turned in jerks and quick clicks could go missing. Your own input is now never lost.
- Other players no longer keep spinning and then snap back. While their input was still on its way, the game assumed they kept moving their mouse exactly as before; it now assumes they hold still until their real input arrives.
- Corrections no longer disturb what the renderer is drawing.

### For testers
- The match status in the log (every 10 seconds) now also shows how evenly your own player turned and moved per tick. `GE_RBCHAOSLOOK=1` (with `GE_RBCHAOS`) also guesses the mouse wrong on purpose.

v1.1.1 plays online with v1.1.0.

## GoldeneyeMP v1.1.0

Online play no longer waits on the network. Your own movement, aim and shots now respond as they do offline, even against players far away.

### New
- Rollback netcode. Before, every machine waited each tick for everyone's input, so a distant player made the whole game hitch and lag (about a second felt against a player across the Atlantic). Now your game guesses what the other players are doing and keeps going. When their real input arrives and the guess was wrong, it quietly goes back and replays those ticks with the right input, all inside one frame. You may see another player snap a little after a sudden turn, never your own view.
- A small input delay of 2 ticks (33 ms) in online matches. It covers most of the trip to a nearby player, so on good connections almost nothing needs correcting.
- The machines in a match keep their clocks in step. One that runs ahead of the others eases back by a tick now and then, so no one ends up correcting much more than the rest.
- The match status in the log (every 10 seconds) now also shows guesses, corrections and clock drift, plus each player's health, kills and position.

### Fixed
- Corrections never replay what you already saw or heard: sounds are not played twice (a sound the corrected game no longer makes is stopped), and music, rumble and the overlay aren't triggered again. A stage change (the end of a match, quitting) waits until every player's input for that moment is in.
- The game now uses its own sine, cosine, tangent, arctangent and power functions, so PCs with different processors (for example Intel and AMD) compute exactly the same game and stay in sync.

### For testers
- `GE_NETLAG=<ms>` holds this machine's match messages back by that long, to try a long-distance match on a LAN. `GE_ROLLBACK=0` plays the old lockstep way. `GE_RBLOG=1` logs every correction.

v1.1.0 can't play online with v1.0.x: update to play.

## GoldeneyeMP v1.0.1

### Fixed
- Online matches between screens of different shapes (for example 16:10 and 16:9) no longer fall out of sync after the first off-centre shot. Everyone now plays at the narrowest screen shape in the room; wider screens show slim side bars.
- Each player's own FOV is used for them on every machine, so a changed FOV no longer splits the match.
- Weapon FOV is off in online matches (it moved where grenades and rockets launch from).
- A desync is logged with what diverged (position, view, health, crosshair, weapons).

v1.0.1 can't play online with v1.0.0: update to play.
## GoldeneyeMP v1.0.0

The first GoldeneyeMP release, built on Project Midas 1.0.2b (below).

### New
- Online multiplayer for two to four players: host a room or join one from the overlay's ONLINE tab. Online rooms are listed on a board anyone with the same version can join, with no port forwarding; LAN games and direct addresses work too.
- Online rooms: a roster with READY / START MISSION, the host's match settings (scenario, arena, limits, weapons, teams and more) shown live to everyone, and chat.
- Matches that end cleanly: if anyone leaves or drops, the match ends for everyone and all go back to the room. A late player's connection shows as WAITING FOR *name*. A crashed host's room leaves the board within about 30 seconds.
- The overlay (`F1`, or `L3 + R3` / GUIDE on a controller): online play, your agent and every setting in one MI6 dossier, with full controller, keyboard and mouse support and an on-screen keyboard.
- SETTINGS > BUTTONS: rebind keys and pad buttons, and save controller layouts.
- Automatic updates: the game checks for new releases at start, and SETTINGS > UPDATES installs them (checksum-verified) and restarts. Stable and Alpha channels.
- An invite to the Infinity Discord, where players meet for matches.

### Fixed
- The watch's inventory shows items at their proper size again.
## 1.0.2b

### New
- Added a Weapon FOV option to keep the gun at its normal size at any FOV.
- Added a HUD Scale option.
- Added an Armor Pickup HUD option.
- Added a Setting Help box that explains the selected option.
- Added an FPS counter option.
- Added an option to mute audio when the window isn't focused.
- Added an option to keep controllers working when the window isn't focused.
- Added an option to stop Aim + Down from crouching.
- Added look up/down settings for mouse and keyboard.
- Added bindable watch up/down keys.
- Added Fast Pause for a faster watch.
- Added support for Project64 save files.

### Fixed
- Fixed auto aim not centring when pressing aim.
- Fixed the Dam truck getting stuck.
- Fixed Bond getting stuck on guards and objects at high frame rates.
- Fixed crackling and uneven gunfire audio (thanks JayBeest).
- Fixed audio not starting on some systems.
- Fixed the crosshair moving in big steps.
- Fixed aim and sniper zoom stuttering at high frame rates.
- Fixed debris, glass and screen animations stuttering at high frame rates.
- Fixed the Wide HUD drifting.
- Fixed Classic Mode on the end credits.
- Fixed Classic Mode N64 AA turning off other Classic Mode parts.
- Fixed level scripts not starting after skipping the intro swirl.
- Fixed the watch inventory skipping items with keys or the D-pad.
- Fixed zoom and lean controls with N64-style pads (thanks JayBeest).
- Fixed target time cheats not saving with Unlock All.
- Fixed building with GCC 15 (thanks Paul Grandperrin).
- Fixed high memory use at startup.
