# PALTALK DJ BOT

![PALTALK DJ BOT](pictures/banner.jpg)

### Created by SodaDaPimp for harrypothed. Wakanda 4 ever.

The PALTALK DJ BOT posts the song VirtualDJ is playing into your Paltalk room, the moment the room hears it. It also takes the room's song requests, plays a soundboard for VIPs, and finds, loads and mixes the requests in VirtualDJ for you. Admins can dot and undot people from the chat.

```
Now playing: 2Pac - California Love [4:26] - requested by KingJay
```

## Download

**[PALTALK DJ BOT 1.0 - Public Release.zip](https://github.com/SodaDaPimp/PALTALK-DJ-BOT/releases/latest)**: the program, ready to run. Unzip it anywhere and double-click `PALTALK DJ BOT Created by SodaDaPimp.exe`. Nothing to install.

The zip holds:

| File | What it is |
|---|---|
| `PALTALK DJ BOT Created by SodaDaPimp.exe` | the bot (the VirtualDJ plugin is inside it) |
| `sounds\` | the soundboard's own sounds: airhorn, hype, rewind |
| `HOW TO USE.txt` | setting it up, every button and every page |
| `HOW TO DO COMMANDS.txt` | every room command, with examples of what the bot answers |
| `README.txt` | the short version |

The full source code is in this repository, and as `PALTALK DJ BOT 1.0 - Source Code.zip` on the [release page](https://github.com/SodaDaPimp/PALTALK-DJ-BOT/releases/latest).

Windows may warn the first time ("Windows protected your PC") because the program isn't signed: click **More info**, then **Run anyway**.

## What it does

- **Posts every song** VirtualDJ plays, about 2 seconds after the room hears it. In a mix it posts as soon as the old song is gone, or after 6 seconds. Songs you only cue in your headphones, quick scratches and teases are never posted.
- **Song requests**: `!request Artist - Title`. With VDJ Auto-Search on, each request is looked up in VirtualDJ and the bot tells the room whether the DJ has it. There's a replay cooldown (45 minutes), 2 requests per person, and the queue survives a restart. When a request comes on, the post says who asked for it.
- **Auto-Load Top Request**: finds the oldest request in VirtualDJ and loads it onto the deck that isn't playing, never onto the deck on air. **Mix Now** mixes over to it.
- **VIP soundboard**: `!airhorn`, `!hype`, `!rewind` and `!shoutout name` play VirtualDJ's sampler pads, with a greeting when a VIP first talks.
- **Admins**: an admin list you can fill by hand or straight from Paltalk's Admin Console. Admins can use `!dot @name` / `!undot @name`, `!autoload`, `!mixnow`, `!skipreq`, `!clearreq`, `!announce` and `!dj on/off/pause/resume`.
- **Bold letters**, your choice in Settings: plain letters, **Bold labels** (just the label at the front is bold, like "**Now playing:** Artist - Title [4:16]"), or **Everything bold**.
- **Every command gets an answer** in the room, and the same command typed twice in 5 seconds is answered once.
- **Tray icon**, Window size from 60% to 100%, and a log of everything it did.

## Pictures

| | |
|:---:|:---:|
| ![Requests](pictures/DJBot-1-Requests.png) | ![Settings](pictures/DJBot-2-Settings.png) |
| **Requests**: the queue, the green one is next | **Settings**: the line it posts, and when |
| ![Room & VIPs](pictures/DJBot-3-Room-and-VIPs.png) | ![Admins](pictures/DJBot-4-Admins.png) |
| **Room & VIPs**: requests, cooldowns, VIPs and their greeting | **Admins**: the admin list, Get admins from Admin Console, !dot / !undot |
| ![How it works](pictures/DJBot-5-How-it-works.png) | |
| **How it works**: the whole guide, inside the program | |

## What you need

- Windows 10 or 11, 64-bit.
- The Paltalk desktop app on the same PC, signed in and in your room. The bot types into the room as that account.
- VirtualDJ (the free version or Pro), 64-bit.
- For `!dot` / `!undot`: the Paltalk account the bot runs on has to be an admin of the room.

## Start

1. Double-click `PALTALK DJ BOT Created by SodaDaPimp.exe`.
2. Click **Install plugin**, then close VirtualDJ and open it again. VirtualDJ Pro runs the plugin by itself. In the free VirtualDJ, pick it as a deck's effect: **LAYOUT > ESSENTIALS**, click the arrow next to a deck's effect name, click the list's top arrow until it says **Full**, then pick **DJBotNowPlaying**. As an effect it leaves the sound exactly as it is. The button turns green, **Plugin: working**.
3. Open your room in Paltalk, pick it under the banner and click **Connect**. The bot posts `DJ Bot Loaded: Created by SodaDaPimp`.
4. Play music.
5. For the soundboard, drag `sounds\airhorn.wav`, `hype.wav` and `rewind.wav` onto VirtualDJ's sampler pads 1, 2 and 3.

All the details are in `HOW TO USE.txt`.

## Room commands

| Who | Commands |
|---|---|
| Everybody | `!np` (`!song`), `!last`, `!lastsongs`, `!request Artist - Title` (`!req`), `!requests` (`!queue`), `!myreq`, `!cancelreq`, `!cancelreq all`, `!dj`, `!djhelp` |
| VIPs | `!airhorn`, `!hype`, `!rewind`, `!shoutout name` |
| Admins | `!autoload`, `!mixnow`, `!skipreq`, `!clearreq`, `!announce`, `!dj on` / `off` / `pause` / `resume`, `!dot @name`, `!undot @name` |

How each one works, and what the bot answers, is in [HOW TO DO COMMANDS.txt](HOW%20TO%20DO%20COMMANDS.txt).

## Build it yourself

| Folder | What is in it |
|---|---|
| `djbot\` | the DJ Bot: what to post, the room commands, the request queue, the soundboard, the window, the tests |
| `vdjplugin\` | the VirtualDJ plugin (`DJBotNowPlaying.dll`): tells the bot what is on each deck, and does search / load / mix / sampler pad for it |
| `paltalk\` | the DJ Bot's link to Paltalk: posts in the room, reads the chat for the bot's commands, and clicks Restrict / Remove Restrictions for `!dot` / `!undot` |
| `sounds\` | the soundboard sounds, made from scratch by `djbot\make_sounds.py` |

Install MinGW-w64 g++ (64-bit) and double-click `Build DJ Bot.bat`. The plugin comes already built in `djbot\`. To build it yourself you need Visual Studio 2022 with C++ (`vdjplugin\build_plugin.bat`). Everything is in [HOW TO BUILD.txt](HOW%20TO%20BUILD.txt).

---

**PALTALK DJ BOT - Created by SodaDaPimp for harrypothed. Wakanda 4 ever.**
