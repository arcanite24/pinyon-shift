# Spec: UI layouts of the HUD, race, results and pause screens

| | |
| --- | --- |
| Spec ID | `SPEC-UI-LAYOUTS` |
| Status | first draft for UI parity: free-roam HUD, race HUD (event card, grid menu, start, racing), the results banner and cash reward, and the pause menu (free roam and in race) measured on hidden oracle frames at 1280 × 720; fonts by shape against the font roles, string ids from the English tables; texture names matched by name only (guess); anchors inferred from one resolution; discovery popups and level-up not captured (interim from the string tables); states and transitions measured on frame sequences (pause, race start, skill chain, finish to free roam) |
| Written | 2026-11-21, specification role ([CLEAN_ROOM.md](../CLEAN_ROOM.md)) |
| Records | none new: no address was read. Fonts: [FORMAT-FONTS](../formats/FONTS.md); strings: [FORMAT-STRINGTABLES](../formats/STRINGTABLES.md); race flow and timing: [SPEC-EVENTS](EVENTS.md); rewards: [SPEC-EVENT-REWARDS](EVENT_REWARDS.md); collectibles: [SPEC-FREEROAM-COLLECTIBLES](FREEROAM_COLLECTIBLES.md) |
| Implements it | `shift-engine` UI (not yet) |

Our own measurements of rendered frames. No game image is in the
repository; this page gives rectangles, colours and string ids only
([LEGAL.md](../LEGAL.md)). The scene files that place these elements
(`media/UI.zip`, `Scenes/ui4/*.bgf`) are not decoded here; a static
probe of them is separate work and wins over these numbers where they
disagree.

## What it is

The screens the player sees around driving: the free-roam HUD, a race's
title card, grid menu, start and racing HUD, the results banner and cash
reward, and the pause menu. For each screen one table gives every
element's rectangle, anchor, font, colour, texture (where one is
recognisable), string id, letter case and when it shows.

Conventions used in every table:

- **Rect** is `x0,y0–x1,y1` in pixels of a 1280 × 720 frame, x1 and y1
  exclusive, measured on the element's lit pixels (text glyphs, a panel's
  fill). Text rectangles are the glyph ink, not the text box.
- **Anchor** is the screen corner or edge the element keeps its distance
  to. Every element sits inside the title-safe rectangle 64,36–1216,684
  (5 % in from each edge): the lap counter's top is at y 33 to 34, the
  place counter's right edge at x 1217, the tachometer's bottom at y 657,
  the help bar's bottom at y 689. Interim: lay every element out in a
  1280 × 720 canvas scaled uniformly to the screen height, keeping its
  distance to the named edge (not verified at another resolution).
- **Font** is the role of FORMAT-FONTS (`A` sans body, `B` condensed slab,
  `D` heavier `B`, `E` heavy italic) by glyph shape, with the **cap height**
  in pixels (the height of a capital or digit, measured). The em is the cap
  height divided by the font's cap height in em (from its metrics).
- **Colour** is sRGB of the lit pixels as rendered (after tone mapping;
  the frames are 8-bit). "Pink" is the UI accent, rendered #F00358 to
  #FF0361 on panels and text (interim: #F5045C). "Panel" is a dark
  translucent box, rendered between #1C1C1C and #465757 depending on the
  scene behind it (interim: black at 60 % opacity).
- **String** is `table / IDS_name` in the English tables; `{0}` marks a
  formatted value. "Not found" means no English string matches the text
  exactly (the scene may hold it, or it is built from parts).
- **Case** is the case drawn. Upper-case text is upper case in the table
  too unless noted.

## a. Free-roam HUD

Oracle: R34 parked in free roam at the FR06 entry (seed `m5-fr22`),
default low chase, frame at script 1560. Also the pause run (seed
`m3-lap-r34`).

| Element | Rect | Anchor | Font, cap height | Colour | Texture | String | Case | Shows / hides |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Tachometer dial (ring, ticks, redline arc) | 1035,505–1212,657 (circle centre 1122,587, outer radius about 88) | bottom right | | ring and ticks white; dark translucent face; redline sector pink from 8 to 10 | probably `I_HUD_ANALOG_BKG` family and `I_HUD_Tach_RED` (name guess) | | | always while driving in free roam and in races; hidden while the pause menu is open |
| Tach numerals 0, 2, 4, 6, 8, 10 (×1000 rpm) | around the ring, `0` at 1062,637–1075,652 and `10` at 1167,637–1184,652 | with the dial | `B`, 15 px | white | | | | with the dial |
| Tach needle | from the hub to the ring | with the dial | | pink line | probably `I_HUD_Tach_Needle2` (name guess) | | | with the dial; points at the engine speed |
| Speed | right-aligned in 1083,571–1162,599 | with the dial | `E`, 27 to 28 px | white; the unused leading zeros of the three-digit field drawn in white at about half opacity, so parked shows faint `00` and a white `0` | | | digits | with the dial |
| Speed unit `km/h` | 1112,553–1141,563 | with the dial | `A`, 10 px | grey (half-opacity white) | | not found | lower case | with the dial; follows the unit setting |
| Gear | 1093,607–1109,624 | with the dial | `E`, 17 px | light grey (#BAB9B8 as rendered) | | | digit (`N`, `R` interim) | with the dial |
| Minimap | about 90,420–280,600, player arrow at 182,523 | bottom left | | roads white fading to transparent towards the edge, no frame or mask border; route line green in races | map tiles (SPEC-FREEROAM-COLLECTIBLES) | | | always while driving; hidden in the pause menu |
| Minimap icons (event, garage, house, barn) | about 18–20 px each | on the map | | icon on a dark disc; a selectable event gets a green ring | `I_Map` icons (SPEC-FREEROAM-COLLECTIBLES) | | | with the map |
| `NEW` tag over a minimap icon | pink box about 38 × 16 above the icon | on the map | `E`, about 10 px | white on pink | | `CareerEventUI / IDS_New` | upper | events the player has not entered |
| Event marker title (here `MEDIA CENTER`) | text 515,208–812,255, icon disc 475,215–518,258 | projected over the event's trigger in the world | `E`, about 40 px | white with a dark drop shadow | | the event's name (Events table) | upper | when the player is in range of an event trigger (world-space anchored) |
| `ENTER NOW` and the X button | pink box 669,243–792,272, text 674,250–761,267 | under the title, right-aligned to it | `B`, 17 px | white on pink | X button glyph | `Activities / IDS_EnterNow` | upper | with the event marker |
| Wristband, car and credits panel | see d. | top right | | | | | | not in the driving HUD; shown in the pause menu |

Confidence: rectangles and colours measured (one frame each, ±2 px);
fonts probable (shape); textures guess. Interim: no credits or
wristband on the driving HUD in free roam (none was drawn in any
free-roam frame).

## b. Race HUD

Oracle: FR22 festival circuit, eight cars, the title's AI at the
player's wheel (seed `m5-fr22`, route `fh1-oracle-race`), captures every
10 to 20 frames over the start and at intervals over the race. The
countdown timing is in [SPEC-EVENTS](EVENTS.md#countdown); frames below
are counted at 60 per second.

### b1. Event title card and grid menu

| Element | Rect | Anchor | Font, cap height | Colour | Texture | String | Case | Shows / hides |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Event type (`FESTIVAL RACE`) | 100,546–413,582 | bottom left | `E`, 36 px | white on a black brush strip (about 75,535–440,590) | brush-stroke panel | `CareerEventUI / IDS_TitleFestivalRace` (one per event type) | upper | from the end of loading through the grid menu, together with the event name |
| Event name | 100,587–950,636 | bottom left | `E`, 45 to 49 px | white on a pink brush strip 0,547–968,647 | brush-stroke panel | the event's name (Events table) | upper | with the event type |
| Grid menu item, selected (`START RACE`) | text 185,194–561,237 on a pink brush 147,163–597,246 | left | `E`, 40 to 43 px | white on pink | brush-stroke panel | `InGame / IDS_RaceMenu` | upper | from about 1.8 s after the card appears until the player confirms |
| Grid menu items, not selected (`DIFFICULTY`, `OPTIONS`, `QUIT RACE`) | text from x 190, rows at y 254–290, 305–339, 355–390 | left | `E`, 34 to 36 px | white on black brush strips | brush-stroke panel | `InGame / IDS_Difficulty`, `PauseMenu / IDS_Options`, `InGame / IDS_QuitRaceMenu` | upper | with the menu |
| Help bar (`SELECT`) | button 76,662–94,678, text 101,660–155,674, on a panel 70,653–165,685 | bottom left | `B`, 14 px | white on panel; A button glyph green | `HUD` button glyph | `HelpButtons / IDS_Select` | upper | with the menu |

Menu row pitch is 50 px (baselines 237, 290, 339, 390); the selected row
is drawn about 20 % larger. Timing: the card was on screen at the first
frame after the load (the frame before was black); the menu appeared
between 100 and 110 frames later and grew over about 10 frames (pink
panel width 430 then 450 px); card and menu were gone 10 frames after
the confirm.

### b2. Start and racing

| Element | Rect | Anchor | Font, cap height | Colour | Texture | String | Case | Shows / hides |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Lap number (`1`) | 70,34–120,82 | top left | `E`, 48 px | white with a soft dark shadow | | | digit | from the HUD's appearance to the finish; `0` on the grid |
| Lap total (`/4`) | 118,33–164,60 | top left, after the lap number | `E`, 27 px | white | | | digits with a slash | with the lap number |
| `LAPS` | 182,34–247,50 | top left | `E`, 16 px | white | | `InGame / IDS_Laps` | upper | with the lap number; a sprint shows progress in percent instead (SPEC-EVENTS) |
| Timer rows (`RACE`, `LAP`, `LAST`, `BEST`) | labels from x 74, values right-aligned to x 215 (230 for a longer value); rows at y 115–129, 143–157, 171–184, 198–212; each on a panel 64–224 wide, 24 px high | top left | `B`, 14 px | white on panel | | `InGame / IDS_Race`, `IDS_CurrentLapTimeLabel`, `IDS_Last`, `IDS_Best` | upper labels; times `mm:ss.fff` | `RACE` from the start; `LAP` from the first lap; `LAST` and `BEST` once a lap is complete |
| `PLACE` | 1024,34–1103,50 | top right | `E`, 16 px | white | | `InGame / IDS_Place` | upper | with the lap number |
| Place and field (`6/8`) | 1117,32–1217,82 | top right | `E`, 50 px for the place, about 27 px for `/8` | white | | | digits | with the lap number |
| Standings rows | four rows, pitch 28 px, text at y 116–130, 143–158, 172–186, 200–214; time panel about 944–1033 and name panel 1037–1213, each about 24 px high | top right | times and names `B`, 14 px; positions `E`, 15 px | white on panel; the player's row white on pink (#FF0361 as rendered) | | the player's own name; opponents' names (AIPlayers table) | names as written; times `mm:ss.fff` for the leader, `+s.fff` gaps for the others | from the HUD's appearance; on the grid the names and positions only (no times); shows the leader and the rows around the player |
| Skill badge (popularity rank, here `166TH`) | disc 604,52–676,114, text 610,80–670,97 | top centre | `E`, about 17 px; suffix smaller | dark text on a white disc with a yellow-green ring | | suffix `InGame / IDS_PopularitySuperscript_N` | upper | while a skill chain is active |
| Skill chain (`40 ×1.0`, `DRAFTING 100`) | 582,136–700,172 | top centre, under the badge | `E`, 14 to 18 px | score yellow (#F7FF26 as rendered), multiplier and skill name white, points yellow | | skill names in `RaceFeats` (`IDS_Draft1`) | upper | while a skill is scoring; fades out after the chain ends |
| Opponent name tags (`MITCHELL`, `★ BARAN`) | about 14 px high over each car, e.g. 329,217–420,232 | world-space over the opponent's car | `B`, 14 px | white with a dark shadow; a star before the nemesis or a rival | | | upper surname | in races, for cars within a range |
| Tachometer, speed, gear, minimap | as in a. | as in a. | | as in a.; in races the minimap draws the route in green | | | | as in a. |
| `GO!` | 564,230–711,294 | centre, upper third | `E`, 64 px | white with a dark shadow | | `InGame / IDS_3_2_1_GO` | upper | one flash at the start signal, shown for less than 40 frames; the 3, 2, 1 are on the start gantry in the world, not in the HUD |

Timing on the oracle start (frames after the confirm press): close shot
of the player's car to about 60; chase camera from about 70; the whole
race HUD (laps `0/4`, place, standings without times, `RACE` timer,
minimap, tachometer) appeared at once between 70 and 90 (no fade seen at
20-frame steps); `GO!` at 210 (not at 190, gone by 230).

Confidence: rectangles and colours measured on 50 frames; the row
appearance rule probable (two rows seen on lap 1, four on lap 3); fonts probable; the skill badge's meaning
probable (it matches the popularity superscripts).

## c. Post-race results

Oracle: the same race, captures 1.4 s and 7.8 s after the finish line
(results presses at the route's 400-frame steps).

| Element | Rect | Anchor | Font, cap height | Colour | Texture | String | Case | Shows / hides |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `FINISHED` | 85,170–372,225 on a black brush 75,167–383,233 | left | `E`, about 45 px | white on black brush | brush-stroke panel | `InGame / IDS_Finished` | upper | the finish banner, over the finish-line camera, until the player continues |
| Place (`6TH PLACE`) | text 95,220–735,320 on a pink brush 0,204–753,337 | left, the brush running off the left edge | `E`, about 80 px | white on pink | brush-stroke panel | the place, `InGame / IDS_Place_N` (`ST`, `ND`, `RD`, `TH`) and `IDS_Place` | upper | with `FINISHED` |
| Help bar (`CONTINUE`, `RESTART`, `RACE RESULTS`, `VIEW REPLAY`) | four panels about 70–190, 195–307, 312–465, 470–616 by 653–689; text 14 to 17 px high at y 659–676 | bottom left, left to right | `B`, 14 px | white on panel; A green, Y yellow, X blue, B red button glyphs | button glyphs | `InGame / IDS_ContinueMenu`, `IDS_RestartMenu`, `IDS_RaceResultsMenu`, `IDS_ViewReplay` | upper | with the banner |
| `CASH REWARD` | 108,151–519,208 | left | `E`, 57 px including the brush | white on black brush | brush-stroke panel | `ScreenTitles / IDS_PostRace_Winnings` | upper | after Continue, the credits screen |
| Breakdown lines (`FINISHED 6TH`, `MILEAGE BONUS`, `DIFFICULTY & ASSISTS BONUS`) | labels from x 148, rows at about 243, 271, 299 (pitch 28) | left | `B`, about 20 px | white on panel | | `OnlineRewards / IDS_Mileage_Bonus_Heading`, `IDS_Difficulty_Bonus_Heading`; first line `InGame / IDS_Finished` and the place | upper | with `CASH REWARD` |
| Breakdown values (`0 Cr`, `400 Cr`, `+40%`) | pink tags just right of each label | left, after the label | `E`, about 18 px | white on pink | | `UnitStrings / IDS_Units_Credits` | as shown (`Cr` mixed case) | with the lines |
| `TOTAL` | 140,390–449,469 | left | `E`, about 75 px | white on black brush | | `OnlineRewards / IDS_Total` | upper | with the lines |
| Total value (`560 Cr`) | 514,380–832,451 on a pink brush 476,360–880,464 | left, after `TOTAL` | `E`, about 70 px | white on pink | | `UnitStrings / IDS_Units_Credits` | as shown | with `TOTAL` |
| `BALANCE: 117,881 Cr` | panel 150,475–410,520 | left, under `TOTAL` | `B`, about 16 px | dark grey text (#2D2D2D as rendered) on a light grey panel | | `OnlineRewards / IDS_Balance` | upper label | with `TOTAL` |

Confidence: two frames; rectangles measured, fonts probable. Interim:
the race results table (`RACE RESULTS`), wristband points and the
level-up screens that follow were not captured; use
SPEC-EVENT-REWARDS for their contents.

## d. Pause menu

Oracle: free roam (seed `m3-lap-r34`; Start pressed, then down once, then
B) and in a race (the same race 25 s after the start). The driving HUD
(tachometer, minimap, standings, race timers) is hidden while the menu
is open; the world keeps rendering behind it.

| Element | Rect | Anchor | Font, cap height | Colour | Texture | String | Case | Shows / hides |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Selected item (`MAP` in free roam, `RESTART` in a race) | text 185,145–323,186 on a pink brush 147,125–362,195 (wider for a longer item) | left | `E`, about 40 px | white on pink | brush-stroke panel | `PauseMenu / IDS_Map`, `IDS_Restart` | upper | while the menu is open; the brush moves with the selection |
| Other items | rows from x 188, pitch 50 px (text bottoms at 237, 285, 337, 387, 437, 487); each on a black brush | left | `E`, about 37 px | white on black brush | brush-stroke panel | free roam: `SETTINGS` (not found), `PauseMenu / IDS_Photo`, `IDS_MessageCentre`, `IDS_SponsorChallenge`, `IDS_MyProfile`, `IDS_Quit`; in a race: `IDS_Map`, `IDS_Photo`, `IDS_SponsorChallenge`, `IDS_MyProfile`, `IDS_QuitRace` | upper | while the menu is open |
| Help bar (`SELECT`, `RESUME`) | panels 70,654–275,684 | bottom left | `B`, 14 px | white on panel; A green, B red glyphs | button glyphs | `HelpButtons / IDS_Select`, `IDS_Resume` | upper | while the menu is open |
| Wristband goal (`COLLECT BLUE WRISTBAND`) | text 833,42–1030,56 on a panel 825,36–1040,62 | top right | `B`, 14 px | wristband colour (#0A9BFA as rendered for blue) on panel | | `InGame / IDS_CollectWristband` with the colour's name | upper | while the menu is open |
| Wristband strip (`HORIZON 2012`, level number) | 1045,34–1209,61 | top right | `E` | white on the wristband colour (#035EAE as rendered) | probably a wristband texture (guess) | | upper | while the menu is open |
| Car name | text 922,69–1136,88 on a panel 912,62–1208,89 | top right | `B`, 19 px | white on panel | | the car's display name (Data_Car) | as written | while the menu is open |
| Class letter and index (`B 461`) | letter on orange (#FF9203 as rendered) 1149,66–1167,83, index on white to 1202 | top right, right end of the car row | letter `E`, index `B`, 14 to 17 px | white on the class colour; dark grey index on white | | | upper | while the menu is open |
| Credits (`117,700 Cr`) | text 1100,93–1192,109 on a light panel 1090,88–1202,113 | top right | `B`, 16 px | dark grey on light grey | | `UnitStrings / IDS_Units_Credits` | as shown | while the menu is open |

Timing: the menu was fully drawn 6 frames after the Start press (not at
2; no growth seen after 6); moving the selection moved the pink brush at
once; after B the driving HUD was back within 2 frames and the event
marker within 6.

Confidence: rectangles measured on two menus (free roam and race),
fonts probable. Interim: the selected item's 20 % size step is as in the
grid menu.

## e. Discovery popups, level-up and wristband

Skipped: no oracle frame. The reference saves have every discount sign
and barn find already found, and no route drives through one. What the
string tables give, for an interim:

| Popup | Strings | Interim layout |
| --- | --- | --- |
| Discount sign smashed | `Flyer / IDS_FlyerCollected` (`DISCOUNT COLLECTED: {0}/{1}`), `Flyer / IDS_FlyerCollected_Message` (total upgrades discount) | the title as an `E` line on a pink brush, the message as a `B` line under it, top centre, a few seconds |
| Barn find rumour or found | `Barnfind / IDS_Spawned_Body` (`NEW BARN FIND RUMOR`), `IDS_Ready_Message`, `IDS_Collect_Popup_Message` | as the discount popup |
| Level-up | `OnlineRewards / IDS_LevelUp` | as the discount popup |
| Wristband | `PostRaceFlow / IDS_WristbandUnlocked`, `IDS_PointsToNextSng` / `IDS_PointsToNextPlr`, `InGame / IDS_WristbandNewAvailable` | after the race results (SPEC-EVENT-REWARDS) |

Confidence: strings confirmed; layout guess. To measure: a seed with an
unfound sign near a road (copy a save from before the treasure map) and a
route that drives through it. The wristband points banner after a race
was captured later (States and transitions, post-race).

## States and transitions

Measured on three more hidden runs (2026-11-21) with captures every 1 to
30 frames: the pause menu in free roam (every frame around each press),
a race start, a skill chain, and a finish through the results table, the
cash reward and the wristband points. Frames are counted at 60 per
second. A pad press takes 2 to 4 frames to show on screen (the route's
press frame to the first changed frame), so a "1 frame" transition below
means the screen changed completely between two consecutive captures.

### Drive HUD (free roam and race)

| State | Visible | Hidden |
| --- | --- | --- |
| Free roam, driving or parked | tachometer, speed, gear, minimap; event marker and `ENTER NOW` when in range of an event | lap, place, timers, standings; wristband and credits panel |
| Free roam, skill chain or sponsor notification | the above plus the chain (top centre) or the notification (bottom centre) | |
| Race, from the chase camera to the finish | lap, `LAPS`, timers, place, standings, tachometer, speed, gear, minimap with the route, name tags, skill chain when scoring, notifications | event marker |
| Pause menu open | menu, help bar, wristband and credits panel | every driving HUD element (the world keeps drawing, frozen) |
| Event card, grid menu, cutscenes, finish banner, results | those screens only | every driving HUD element |

| Transition | Measured | Confidence |
| --- | --- | --- |
| Race HUD in (end of the start cutscene) | every race HUD element appears in one frame (none at the capture before, all at full size and opacity at the next, 2 frames apart); no slide or fade | confirmed (2-frame steps) |
| Race HUD out at the finish | the whole HUD is gone in the first frame of the finish camera, between two 30-frame captures; the finish banner is on at the next | probable (30-frame steps) |
| Free-roam HUD back after a race | none on the first free-roam frames after loading, on within 250 frames (the HUD and event marker at 12104, not at 11860) | probable (coarse) |
| Skill chain, scoring | top centre: score (yellow) with `×1.0` multiplier, skill name and points on the line below; the score counts up from its start value to its total over about 40 frames | measured (5-frame steps) |
| Skill chain, banked | when the chain ends the skill-name line fades in about 5 frames; the total then appears about twice its size and faint, shrinking to its normal size and full white over about 10 frames; the rank disc (top centre) fades in over about 5 to 10 frames as the total turns yellow; both hold about 30 frames and fade out in about 5 | measured (5-frame steps) |
| Sponsor notification | bottom centre, above the car: a yellow tag (`RANK {0} UNLOCKED!`, `SponsorChallengeScreen / IDS_RankUnlocked`, 569,580–713,602, dark text) over a dark panel 525,605–760,655 with the sponsor logo on white (532,612–590,650), the reward (`+15,000 Cr`, white `B` 18 px, 602,612–699,630) and the challenge name (yellow `B` 12 px, 602,637–749,649); appeared between two 30-frame captures and stayed at least 180 frames without moving | measured position; in and out animation not resolved |

### Pause menu

| State | Visible |
| --- | --- |
| Open | the item list with the selection on a pink brush, the help bar (`SELECT`, `RESUME`), the wristband goal, the wristband strip, the car row and the credits panel |
| Closed | the drive HUD |

| Transition | Measured | Confidence |
| --- | --- | --- |
| Open (Start) | complete in one frame: nothing at 2 frames after the press, the whole menu and both top-right panels at full size and opacity at 3; no slide, fade or growth over the next 14 frames | confirmed (1-frame steps) |
| Close (B) | complete in one frame: menu and panels gone and the drive HUD back at 2 frames after the press; the event marker returns about 4 frames later | confirmed |
| Selection move (down) | a cross-fade of about 3 frames: at the first changed frame both the old and the new item's brushes are dark pink and the new item is already at its larger size; one frame later the new brush is almost fully pink, the next fully; the old item shrinks at once | confirmed (1-frame steps) |

### Pre-race and start

| Transition | Measured | Confidence |
| --- | --- | --- |
| Event card in | on at the first frame after the load screen (the frame before is black); no slide seen | probable (the load-screen edge is a cut) |
| Grid menu in | from nothing to nearly full in 4 frames, then about 4 more frames of the brushes growing by a few pixels | measured (4-frame steps) |
| Card and grid menu out (A on `START RACE`) | both gone within 4 frames of the press; then 4 to 10 black frames, a bright white flash fading over about 6 frames into the start cutscene (the flash is the scene, not UI) | measured (2-frame steps) |
| `GO!` | one flash under 40 frames long (see b2) | measured on one run; a second run's start came earlier than its captures |

### Post-race

| State | Visible | How it advances |
| --- | --- | --- |
| Finish banner | `FINISHED`, the place on a pink brush, the help bar `CONTINUE`, `RESTART`, `RACE RESULTS`, `VIEW REPLAY` | waits for a button; X opens the results table, A continues |
| Race results table | see the table below; help bar `BACK` only | waits; B returns to the banner |
| Cash reward | `CASH REWARD`, the breakdown lines, `TOTAL` and the value, `BALANCE` | advances on its own to the wristband points |
| Wristband points | `POINTS EARNED`, the wristband, `COLLECT IT FROM RACE CENTRAL`, a `PLEASE WAIT` spinner bottom left | A: fade to black, load screen, free roam |

| Transition | Measured | Confidence |
| --- | --- | --- |
| Banner in | on at the first capture after the finish camera starts (30-frame steps) | probable |
| Results table in (X) and out (B) | cuts: the whole table within 4 frames of X, the banner back within 4 frames of B | confirmed (4-frame steps) |
| Banner out (A) | staggered: `FINISHED` gone and the place brush moved left at 4 frames, the place gone at 8; the help bar stays until the cash reward starts, about 60 frames after the press | measured (4-frame steps) |
| Cash reward | the title and the first line (`FINISHED 4TH  0 Cr`) first, over a close shot of the car, at about 60 frames after the press; all lines, `TOTAL` and `BALANCE` within the next 30 frames, over a wider shot | measured (30-frame steps) |
| Wristband points | replaced the cash reward on its own about 160 to 180 frames after the cash reward began | measured (60-frame steps) |
| Back to free roam (A) | the screen darkens over about 12 frames to black, black for about 30 frames, the load screen fades in over about 15 frames | measured (4 to 15-frame steps) |

Race results table (measured, one frame; the table is drawn tilted, rising
to the right by about 2.8°, so rectangles are approximate):

| Element | Rect | Anchor | Font, cap height | Colour | String | Case | Shows / hides |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `RACE RESULTS` | 160,165–590,230 on a black brush from x 135 | top left | `E`, about 45 px | white on black brush | `ScreenTitles / IDS_PostRace_RaceResults` | upper | with the table |
| Header strip (`POS`, `DRIVER`, `CLASS`, `CAR`, `BEST LAP`, `TOTAL`) | white strip from 178,240 (left) to 1095,200 (right), about 26 px high | top left | `B`, about 16 px | dark text on white | `Scoreboard / IDS_Pos`, `IDS_Driver`, `IDS_Class`, `IDS_Car`; `InGame / IDS_Header_Best_Lap`, `IDS_Header_Total` | upper | with the table |
| Rows (eight) | from 180,270 to 1110,500; row pitch 29 px; columns at about x 190 (position), 240 (driver), 552 (class badge), 614 (car), 895 (best lap), 1000 (total) at the first row | top left | `B`, about 16 px | white on dark brushed rows; the player's row on a lighter grey; class badge white letter on the class colour (A red, B orange) with the index on white | driver names; car short names (Data_Car) | names as written; times `mm:ss.fff` | with the table |
| Help bar `BACK` | 70,654–150,684 | bottom left | `B`, 14 px | white on panel, B red glyph | `HelpButtons / IDS_Back` | upper | with the table |

Wristband points banner (measured, one frame): `POINTS EARNED`
(`PostRaceFlow / IDS_PointsEarned`, `E`, white on a black brush,
103,160–575,225); the wristband in its colour, 95,222–454,361, with the
level number in a white badge; `COLLECT IT FROM RACE CENTRAL`
(`PostRaceFlow / IDS_WristbandAvailableLn2`, `B`, dark text on a light
grey panel 100,355–440,395); `PLEASE WAIT` with the festival spinner icon
bottom left, 60,638–227,687 (`Main / IDS_Please_Wait_Title`).

### Scene names at run time

Not established. The runtime's file-open trace sees `media/UI.zip` opened
once at start-up and nothing below it: the game reads scene members
through its own archive reader, which the trace does not hook. Checking
the static scene answer needs a hook on that reader (probable cost: one
runtime hook and a log line per member); not done in this timebox.

### Reference captures

Local diff references, one 1280 × 720 PNG each, in
`shift-engine/out/oracle/ui/` (ignored by git there, never committed in
either repository):

| File | Screen and state |
| --- | --- |
| `hud-freeroam.png` | free-roam drive HUD, parked |
| `hud-freeroam-event-marker.png` | free-roam HUD with an event marker and `ENTER NOW` |
| `pause-freeroam.png` | pause menu open, first item selected, career panels |
| `pause-freeroam-select-wipe.png` | the first frame of a selection move (cross-fade) |
| `pause-freeroam-settings.png` | pause menu, second item selected |
| `race-card.png` | event title card |
| `race-grid-menu-in.png` | grid menu at its first frame |
| `race-grid.png` | grid menu settled, with the help bar |
| `race-hud-start.png` | race HUD at its first frame on the grid |
| `race-hud.png` | race HUD while racing, skill chain counting |
| `race-hud-skill-banked.png` | skill chain banked, rank disc shown |
| `race-hud-notification.png` | sponsor notification over the race HUD |
| `finish.png` | finish banner with the help bar |
| `finish-exit.png` | the banner's first exit frame |
| `results.png` | race results table |
| `results-credits-building.png` | cash reward, lines appearing |
| `results-credits.png` | cash reward complete |
| `postrace-points-earned.png` | wristband points banner |
| `postrace-fade-out.png` | the fade to black after the wristband points |

Missing: the pause menu in a race (its layout is in d.), discovery and
level-up popups, a wristband unlocked banner (this save had points to
collect, not a new wristband), the `GO!` frame in the dense run.

## State

Each screen shows or hides as a whole on the triggers in the tables; the
only per-frame state is the selection in a menu, the HUD values (speed,
gear, engine speed, lap, place, timers, standings) and the skill chain.

## Rates and timing

- HUD values update every rendered frame.
- Measured transitions are short: the pause menu opens in at most 6
  frames, the grid menu grows over about 10, the race HUD appears at
  once, `GO!` lasts under 40 frames.
- Captures were 2 to 20 frames apart, so a fade shorter than the step
  was not resolved.

## Unknowns

| Unknown | Confidence of the current reading | What to do meanwhile |
| --- | --- | --- |
| Anchoring and scaling at other resolutions and aspect ratios | one resolution; every element inside the 5 % title-safe rectangle | scale a 1280 × 720 layout to the screen height and anchor each element to its edge |
| Exact fonts and sizes | shape against the four roles; cap heights measured | use the role and cap height given |
| Textures | names matched by appearance (guess); the brush-stroke panels not identified | flat panels with the given colours, or the brush textures once the scene probe names them |
| `SETTINGS`, `km/h` and a few labels | no exact English string | use the drawn text |
| Level-up, wristband unlocked and discovery popups | not captured (the results table and wristband points are, in States and transitions) | the interim above |
| Animation curves | step sizes 2 to 20 frames | cut on and off as measured |

## Tolerances

- Element rectangles within 3 px of the table at 1280 × 720; text cap
  heights within 2 px.
- Colours within 8 per channel of the rendered values on a neutral
  background.
- Show and hide within one capture step (2 to 20 frames) of the
  measured transition.

## Tests

Oracle frames, hidden at 1280 × 720 on pinned seed copies, deleted after
measuring:

| Screen | Seed and route | Frames |
| --- | --- | --- |
| Free-roam HUD, event marker | `m5-fr22`, `fh1-oracle-race` | script 1560 |
| Event card, grid menu, start | `m5-fr22`, `fh1-oracle-race` and a copy with captures every 20 frames from 2900 to 3400 | 2600 to 3400 |
| Racing HUD | the same | 4030 to 9700 |
| Results banner, cash reward | the same | 10100, 10500 |
| Pause, free roam | `m3-lap-r34`, oracle-lap prefix then Start, Down, B | 1602 to 1860 |
| Pause, in race | `m5-fr22`, Start 25 s into the race | 4420, 4460 |

An implementation passes when each listed element's rectangle, colour
and visibility match within the tolerances above on its own frames of
the same moments.
