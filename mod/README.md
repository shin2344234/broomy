# Broomy 1.0.19

For Crimson Desert exe 1.0.0.4090 (game 2.07.02), exe 1.0.0.4014 (game 2.07.01)
and exe 1.0.0.3999 (game 2.07.00). On exe 1.0.0.3850 or 1.0.0.3840 use Broomy 1.0.16, on exe 1.0.0.3732 use Broomy 1.0.14, on exe 1.0.0.3663 use Broomy 1.0.13, and on an older game Broomy 1.0.11.

1.0.19 gives Broomy when another mod has already hooked one of the game
functions Broomy uses to grant the broom. 1.0.18 refused to hook there, so the
broom never showed up. If a hook still fails, the log now names which one.
Reported by ardenness. 1.0.18 already runs on 2.07.02, and 1.0.19 is checked
against the 4090 exe too. It is not tested in play. If you play it, please say
how it went, working or not.

1.0.18 is the port to 4014. 1.0.17 can't find the game's loading message there,
so it never gives your save the broom. 1.0.18 finds it by the game's own code.
It also looks for the right mount call message. 1.0.17 matched a different one
and missed calls for a mount that was already out. 1.0.18 is checked against the
4014 exe and not tested in play. If you play it on 4014, please say how it went, working or not.

1.0.17 is the port to 3999. That update took the class names out of the exe,
so the plugin finds the loader, the chart, the roster and the requests another
way. It also reads the new characterinfo and interactioninfo layouts, the new
map icon and the charts' new node size. It doesn't run on 2.06.x. I rode Broomy on
3999 before this went out.

1.0.16 fixes the side saddle. Each foot used to be turned to one fixed angle
that ignored the shin, so the feet twisted, and the neck and head jumped a few
degrees on some frames. The feet now hang off the shins the way they do
astride, and the neck and head start every frame from the astride pose. It is
not tested in play.

1.0.15 is the port to 3840, which changed the layout of the game's tables
and charts. In my game on 3840 the d-pad radials worked, and so did loading
a bounty onto Broomy and unloading it. That was a test build, though, and
this release build is not tested in play.

It also adds the SideSaddle setting, which seats the riders sideways on
Broomy's left side, and fixes the Wyvern's roars still playing on a Broomy
whose charts another mod had changed. The side saddle and the roar fix are
not tested in play either.

1.0.13 fixes three rare timing faults between the game's own threads. Broomy
could miss a table it built, refuse to clear a fainted Broomy just after a load,
or enter a lock before it was set up. Nothing in how Broomy plays changes.

Pearl Abyss built a flying broom mount and never switched it on. The model,
its skeleton and its animations are all in the game's archives. This plugin
turns it into Broomy, a mount of its own in the saddle wedge of the
Character radial. Kliff, Damiane and Oongka can all ride it. No other mount
is changed.

## Installing

Copy `Broomy.asi` into the game's `bin64` folder, next to
`CrimsonDesert.exe`, with the game closed. You need an ASI loader there
already. Ultimate ASI Loader installed as `winmm.dll` is what most Crimson
Desert setups use, and the Definitive Mod Manager installs one for you.

No game file is modified. The first time it runs, the plugin writes
`Broomy.ini` beside itself with every setting at its default. An ini you
already have is left alone.

## Getting Broomy

Load a save. A few seconds later the plugin looks for Broomy among your
mounts, and if it is missing, a wild horse the game has loaded joins your
roster as Broomy. With no wild horse nearby, another wild animal joins
instead after a few more seconds, never a person. It happens once per save. A save that has Broomy already is
left alone.

Broomy is in the saddle wedge on the Character radial, after the horses and
the Wyvern. Choose it there, and the call key calls Broomy from then on, the
way it calls any mount you choose. Kliff, Damiane and Oongka share the one
Broomy. A save from an earlier version keeps its Broomy, which moves to the
saddle wedge.

Another mod that changes the horse list, the Vehicle mount group or the
saddle wedge's lists no longer pushes Broomy out of the wedge. Broomy's
entry goes after whatever that mod left there.

## Riding

Mount from either side. On the ground Broomy hovers and moves about, and at
rest it floats gently up and down. Jump to take off. The broom dips and the
rider pushes off the ground with both feet. In the air the nose turns to
follow the camera, the run key boosts, and letting go of the stick holds
Broomy in place. The flying controls are the Wyvern's.

The faster Broomy flies, the further the rider leans over the handle, from
mostly upright at a slow push to down against it at full boost. In level
flight the broom holds still, so the hands stay on the grip.

After a faint the game lets you call Broomy again within a second, where it
used to make you wait five minutes. If the game still says "Cannot summon
because it's fainted" or "because it's dead", that press is refused, and the
next one brings a fresh Broomy.

With Speeder Bike installed and both mounts out, Kliff's riding pose follows
the one he's sitting on, so getting off the speeder and onto Broomy no longer
leaves him in the speeder's pose, or the other way round. The speeder's
engine stays off while he gets on Broomy and rides it, with Speeder Bike
1.0.5 or later.

On a controller the speed follows how far the left stick is pushed. The
boost and the keyboard always move at full speed.

## Bounties

Broomy takes a bounty the way a horse does. With a bound bounty on your
shoulder, walk up to Broomy and press Load. You don't need focus for it. He
is laid across the broom behind the seat and stays there while you fly. To
take him back, get off and press Unload beside the broom.

You can also skip the load and climb on with him on your shoulder, as on a
horse. He rides there through the flight and is still on your shoulder when
you get off.

## Settings

All of them live in `Broomy.ini` and are read when the game starts.

    GiveBroomy=1       give Broomy to a save that does not have it
    GroundSpeed=250    speed on the ground, percent of the Wyvern's
    FlightSpeed=250    speed in the air, percent of the Wyvern's
    BoostSpeed=200     the boost, percent of Broomy's flight speed
    ClimbSpeed=200     climbing and diving, percent of the Wyvern's
    Braking=1500       how hard it stops when you let go, percent of the Wyvern's
    TurnSpeed=200      how fast it turns, percent of the Wyvern's
    SlowestPush=15     speed at the lightest stick push, percent of full
    SideSaddle=0       1 rides side-saddle, both legs over the left side

At the defaults Broomy cruises at 62.5 m/s and boosts at 125, and stops
from full cruise in under a second. Set `SlowestPush=100` for one speed
whatever the push.

With `SideSaddle=1` the rider sits sideways with both legs hanging over
Broomy's left side, chest and head turned to face ahead and both hands on
the grip. The lean at speed, the climb, the dive and the push-off all keep
that seat. Getting on and off still swings a leg over as before, and the
rider turns into the side-saddle seat as the mount ends.

Fly down to within 20 m of the ground and Broomy descends and lands. Level
or climbing, it stays at the height you fly.

INI Master (https://www.nexusmods.com/crimsondesert/mods/3578) can edit these
with a label and range for each.

## Uninstalling

Back up your saves, then delete the `Broomy` files from `bin64`. Saves
with Broomy loaded without the plugin in testing, but one player's save
stopped at the loading screen once the plugin was gone, and the cause is
not known yet. Choose a horse in the saddle wedge before your last save
with the plugin, so the save does not name Broomy's list as the chosen
one. If you save without the plugin, that save loses Broomy, and putting
the plugin back gives you a new one.

## Known limits

- With Broomy chosen in the saddle wedge, the call key does nothing while
  you fall, so choose Blackstar's wedge first if you want Blackstar to catch
  you.
- Some places refuse every summon, the Abyss Nexus among them. That is the
  game's own rule. Flight Freedom 1.1.8 lifts it with its BlockedSummon
  setting.
