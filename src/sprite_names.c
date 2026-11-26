// Names of SMW's normal sprites 0x00-0xC8, for the cheat menu's labels (the item box
// drops sprite (value + 0x73) & 0xFF): a short one for the CHEATS page's row, a full one
// for the ITEM BOX list. Only built with SMW_CHEATS.
//
// Source: the sprite table on SnesLab (https://sneslab.net/wiki/Super_Mario_World/Sprites,
// revision 2839), cross-checked against upstream's function names (SprXXX_Name in
// smw_0x.c). They differ only at 0x95: SnesLab's name is used (Chargin' Chuck, like
// 0x91); upstream calls it Spr095_ClappinChuck. The comment after each entry is SnesLab's
// name; the full names are it, cut to fit.
//
// The names have to fit the menu: at most 12 characters (kSpriteName_MaxLen) and 26
// (kSpriteName_FullMaxLen: a list row with its FAV tag), and only the characters the
// bottom-screen font has (A-Z 0-9 space . , - ! ? ' ( ) : / + < > =).
#include <stddef.h>

#include "sprite_names.h"

#ifdef SMW_CHEATS

static const struct { const char *name, *full; } kSpriteNames[kSpriteName_Count] = {
  { "SHELLESS GRN", "GREEN KOOPA WITHOUT SHELL" }, // 00 Green Koopa Troopa without shell
  { "SHELLESS RED", "RED KOOPA WITHOUT SHELL" }, // 01 Red Koopa Troopa without shell
  { "SHELLESS BLU", "BLUE KOOPA WITHOUT SHELL" }, // 02 Blue Koopa Troopa without shell
  { "SHELLESS YLW", "YELLOW KOOPA WITHOUT SHELL" }, // 03 Yellow Koopa Troopa without shell
  { "GREEN KOOPA", "GREEN KOOPA TROOPA" },       // 04 Green Koopa Troopa
  { "RED KOOPA", "RED KOOPA TROOPA" },           // 05 Red Koopa Troopa
  { "BLUE KOOPA", "BLUE KOOPA TROOPA" },         // 06 Blue Koopa Troopa
  { "YELLOW KOOPA", "YELLOW KOOPA TROOPA" },     // 07 Yellow Koopa Troopa
  { "GRN PARA FLY", "GREEN PARATROOPA, FLYING" }, // 08 Green Koopa Paratroopa flying left
  { "GRN PARA HOP", "GREEN PARATROOPA, HOPPING" }, // 09 Green Koopa Paratroopa bouncing
  { "RED PARA V", "RED PARATROOPA, VERTICAL" },  // 0A Red Koopa Paratroopa flying vertically
  { "RED PARA H", "RED PARATROOPA, SIDEWAYS" },  // 0B Red Koopa Paratroopa flying horizontally
  { "YLW PARA", "YELLOW PARATROOPA" },           // 0C Yellow Koopa Troopa with wings
  { "BOB-OMB", "BOB-OMB" },                      // 0D Bob-omb
  { "KEYHOLE", "KEYHOLE" },                      // 0E Keyhole
  { "GOOMBA", "GOOMBA" },                        // 0F Goomba
  { "WING GOOMBA", "BOUNCING WINGED GOOMBA" },   // 10 Bouncing Goomba with wings
  { "BUZZY BEETLE", "BUZZY BEETLE" },            // 11 Buzzy Beetle
  { "UNUSED", "UNUSED" },                        // 12 Unused
  { "SPINY", "SPINY" },                          // 13 Spiny
  { "SPINY EGG", "SPINY EGG (FALLING)" },        // 14 Spiny falling (Lakitu's egg)
  { "CHEEP SWIM H", "CHEEP CHEEP, SIDEWAYS" },   // 15 Cheep Cheep swimming horizontally
  { "CHEEP SWIM V", "CHEEP CHEEP, VERTICAL" },   // 16 Cheep Cheep swimming vertically
  { "FLYING CHEEP", "FLYING CHEEP CHEEP" },      // 17 Cheep Cheep flying (generator)
  { "JUMP CHEEP", "JUMPING CHEEP CHEEP" },       // 18 Cheep Cheep jumping to the surface
  { "LEVEL MSG", "LEVEL MESSAGE 1 TEXT" },       // 19 Display text from level message 1
  { "PIRANHA", "PIRANHA PLANT" },                // 1A Classic Piranha Plant
  { "FOOTBALL", "BOUNCING FOOTBALL" },           // 1B Bouncing football in place
  { "BULLET BILL", "BULLET BILL" },              // 1C Bullet Bill
  { "HOP FLAME", "HOPPING FLAME" },              // 1D Hopping Flame
  { "LAKITU", "LAKITU" },                        // 1E Lakitu
  { "MAGIKOOPA", "MAGIKOOPA" },                  // 1F Magikoopa
  { "MAGIC", "MAGIKOOPA'S MAGIC" },              // 20 Magikoopa's magic
  { "MOVING COIN", "MOVING COIN" },              // 21 Moving coin
  { "NET KOOPA GV", "GREEN NET KOOPA, VERTICAL" }, // 22 Green vertical net Koopa
  { "NET KOOPA RV", "RED NET KOOPA, VERTICAL" }, // 23 Red vertical net Koopa
  { "NET KOOPA GH", "GREEN NET KOOPA, SIDEWAYS" }, // 24 Green horizontal net Koopa
  { "NET KOOPA RH", "RED NET KOOPA, SIDEWAYS" }, // 25 Red horizontal net Koopa
  { "THWOMP", "THWOMP" },                        // 26 Thwomp
  { "THWIMP", "THWIMP" },                        // 27 Thwimp
  { "BIG BOO", "BIG BOO" },                      // 28 Big Boo
  { "KOOPA KID", "KOOPA KID" },                  // 29 Koopa Kid
  { "CEIL PIRANHA", "UPSIDE-DOWN PIRANHA PLANT" }, // 2A Upside-down Piranha Plant
  { "SUMO BOLT", "SUMO BROTHER'S LIGHTNING" },   // 2B Sumo Brother's lightning
  { "YOSHI EGG", "YOSHI EGG" },                  // 2C Yoshi egg
  { "BABY YOSHI", "BABY YOSHI" },                // 2D Baby Yoshi
  { "SPIKE TOP", "SPIKE TOP" },                  // 2E Spike Top
  { "SPRINGBOARD", "PORTABLE SPRINGBOARD" },     // 2F Portable springboard
  { "DRY BONES", "DRY BONES, THROWS BONES" },    // 30 Dry Bones that throws bones
  { "BONY BEETLE", "BONY BEETLE" },              // 31 Bony Beetle
  { "LEDGE BONES", "DRY BONES, STAYS ON LEDGES" }, // 32 Dry Bones that stays on ledges
  { "PODOBOO", "PODOBOO" },                      // 33 Podoboo (vertical fireball)
  { "BOSS FIRE", "BOSS FIREBALL" },              // 34 Boss fireball
  { "YOSHI", "YOSHI" },                          // 35 Yoshi
  { "UNUSED", "UNUSED" },                        // 36 Unused
  { "BOO", "BOO" },                              // 37 Boo
  { "EERIE", "EERIE" },                          // 38 Eerie that moves straight
  { "WAVE EERIE", "EERIE, MOVES IN A WAVE" },    // 39 Eerie that moves in a wave
  { "URCHIN FIXED", "URCHIN, FIXED DISTANCE" },  // 3A Urchin that moves a fixed distance
  { "URCHIN WALLS", "URCHIN, BETWEEN WALLS" },   // 3B Urchin that moves between walls
  { "WALL URCHIN", "URCHIN, FOLLOWS WALLS" },    // 3C Urchin that follows walls
  { "RIP VAN FISH", "RIP VAN FISH" },            // 3D Rip Van Fish
  { "P-SWITCH", "P-SWITCH" },                    // 3E P-switch
  { "PARA-GOOMBA", "PARA-GOOMBA" },              // 3F Para-Goomba
  { "PARA-BOMB", "PARA-BOMB" },                  // 40 Para-Bomb
  { "DOLPHIN", "DOLPHIN, ONE DIRECTION" },       // 41 Dolphin that swims and jumps in one direction
  { "DOLPHIN BACK", "DOLPHIN, BACK AND FORTH" }, // 42 Dolphin that swims and jumps back and forth
  { "DOLPHIN V", "DOLPHIN, UP AND DOWN" },       // 43 Dolphin that swims and jumps up and down
  { "TORPEDO TED", "TORPEDO TED" },              // 44 Torpedo Ted
  { "DIR. COINS", "DIRECTIONAL COINS" },         // 45 Directional coins
  { "DIG CHUCK", "DIGGIN' CHUCK" },              // 46 Diggin' Chuck
  { "JUMPING FISH", "SWIMMING/JUMPING FISH" },   // 47 Swimming/jumping fish (Cheep Cheep)
  { "CHUCK ROCK", "DIGGIN' CHUCK'S ROCK" },      // 48 Diggin' Chuck's rock
  { "GROWING PIPE", "GROWING/SHRINKING PIPE" },  // 49 Growing/shrinking pipe
  { "GOAL SPHERE", "GOAL POINT QUESTION SPHERE" }, // 4A Goal Point Question Sphere
  { "PIPE LAKITU", "PIPE-DWELLING LAKITU" },     // 4B Pipe-dwelling Lakitu
  { "EXPL. BLOCK", "EXPLODING BLOCK" },          // 4C Exploding block
  { "MONTY MOLE", "MONTY MOLE, GROUND" },        // 4D Monty Mole, ground-dwelling
  { "LEDGE MOLE", "MONTY MOLE, LEDGE" },         // 4E Monty Mole, ledge-dwelling
  { "JUMP PIRANHA", "JUMPING PIRANHA PLANT" },   // 4F Jumping Piranha Plant
  { "FIRE PIRANHA", "JUMPING FIRE PIRANHA PLANT" }, // 50 Jumping Piranha Plant that spits fireballs
  { "NINJI", "NINJI" },                          // 51 Ninji
  { "MOVING HOLE", "GHOST HOUSE MOVING HOLE" },  // 52 Moving hole in ghost house ledge
  { "THROW BLOCK", "THROW BLOCK" },              // 53 Throw block sprite
  { "NET DOOR", "CLIMBING NET DOOR" },           // 54 Revolving door for climbing net
  { "CHECKER H", "CHECKERBOARD, SIDEWAYS" },     // 55 Checkerboard platform, horizontal
  { "ROCK PLAT H", "ROCK PLATFORM, SIDEWAYS" },  // 56 Flying rock platform, horizontal
  { "CHECKER V", "CHECKERBOARD, VERTICAL" },     // 57 Checkerboard platform, vertical
  { "ROCK PLAT V", "ROCK PLATFORM, VERTICAL" },  // 58 Flying rock platform, vertical
  { "TURN BRDG HV", "TURN BLOCK BRIDGE, H AND V" }, // 59 Turn block bridge, horizontal and vertical
  { "TURN BRDG H", "TURN BLOCK BRIDGE, H" },     // 5A Turn block bridge, horizontal
  { "FLOAT BROWN", "FLOATING BROWN PLATFORM" },  // 5B Floating brown platform
  { "CHECKER FLT", "FLOATING CHECKERBOARD" },    // 5C Floating checkerboard platform
  { "SMALL ORANGE", "SMALL ORANGE PLATFORM" },   // 5D Small orange floating platform
  { "LARGE ORANGE", "LARGE ORANGE PLATFORM" },   // 5E Large orange floating platform
  { "SWING PLAT", "SWINGING BROWN PLATFORM" },   // 5F Swinging brown platform
  { "FLAT SWITCH", "FLAT PALACE SWITCH" },       // 60 Flat switch palace switch
  { "SKULL RAFT", "FLOATING SKULLS" },           // 61 Floating skulls
  { "LINE PLAT", "LINE-GUIDED PLATFORM" },       // 62 Brown line-guided platform
  { "LINE CHECKER", "LINE-GUIDED CHECKERBOARD" }, // 63 Brown/checkered line-guided platform
  { "LINE ROPE", "LINE-GUIDED ROPE" },           // 64 Line-guided rope mechanism
  { "CHAINSAW", "CHAINSAW (LINE-GUIDED)" },      // 65 Chainsaw (line-guided)
  { "CEILING SAW", "UPSIDE-DOWN CHAINSAW" },     // 66 Upside-down chainsaw (line-guided)
  { "LINE GRINDER", "GRINDER (LINE-GUIDED)" },   // 67 Grinder, line-guided
  { "LINE FUZZY", "FUZZY (LINE-GUIDED)" },       // 68 Fuzzy, line-guided
  { "UNUSED", "UNUSED" },                        // 69 Unused
  { "COIN CLOUD", "COIN GAME CLOUD" },           // 6A Coin game cloud
  { "WALL SPRNG L", "WALL SPRINGBOARD, LEFT" },  // 6B Wall springboard (left wall)
  { "WALL SPRNG R", "WALL SPRINGBOARD, RIGHT" }, // 6C Wall springboard (right wall)
  { "INVIS BLOCK", "INVISIBLE SOLID BLOCK" },    // 6D Invisible solid block
  { "DINO-RHINO", "DINO-RHINO" },                // 6E Dino-Rhino
  { "DINO-TORCH", "DINO-TORCH" },                // 6F Dino-Torch
  { "POKEY", "POKEY" },                          // 70 Pokey
  { "SUPERKOOPA R", "SUPER KOOPA, RED CAPE" },   // 71 Super Koopa with red cape
  { "SUPERKOOPA Y", "SUPER KOOPA, YELLOW CAPE" }, // 72 Super Koopa with yellow cape
  { "SUPERKOOPA", "SUPER KOOPA ON THE GROUND" }, // 73 Super Koopa on the ground
  { "MUSHROOM", "MUSHROOM" },                    // 74 Mushroom
  { "FIRE FLOWER", "FIRE FLOWER" },              // 75 Flower
  { "STAR", "STAR" },                            // 76 Star
  { "FEATHER", "FEATHER" },                      // 77 Feather
  { "1-UP", "1-UP MUSHROOM" },                   // 78 1-Up mushroom
  { "VINE", "GROWING VINE" },                    // 79 Growing vine
  { "FIREWORK", "FIREWORK" },                    // 7A Firework
  { "GOAL TAPE", "GOAL TAPE" },                  // 7B Goal tape
  { "PEACH", "PEACH (AFTER BOWSER)" },           // 7C Peach (after the Bowser fight)
  { "P-BALLOON", "P-BALLOON" },                  // 7D P-Balloon
  { "RED COIN", "FLYING RED COIN" },             // 7E Flying red coin
  { "GOLD SHROOM", "FLYING GOLDEN MUSHROOM" },   // 7F Flying golden mushroom
  { "KEY", "KEY" },                              // 80 Key
  { "CHANGE ITEM", "CHANGING ITEM" },            // 81 Changing item
  { "BONUS GAME", "BONUS GAME" },                // 82 Bonus game sprite
  { "FLY BLOCK L", "FLYING ? BLOCK, LEFT" },     // 83 Flying question block that flies left
  { "FLY BLOCK LR", "FLYING ? BLOCK, TO AND FRO" }, // 84 Flying question block that flies back and forth
  { "UNUSED", "UNUSED" },                        // 85 Unused
  { "WIGGLER", "WIGGLER" },                      // 86 Wiggler
  { "LAKITU CLOUD", "LAKITU'S CLOUD" },          // 87 Lakitu's cloud
  { "WINGED CAGE", "WINGED CAGE (UNUSED)" },     // 88 Winged cage (unused)
  { "LAYER3 SMASH", "LAYER 3 SMASH" },           // 89 Layer 3 Smash
  { "BIRD", "YOSHI'S HOUSE BIRD" },              // 8A Yoshi's House bird
  { "HOUSE SMOKE", "YOSHI'S HOUSE SMOKE" },      // 8B Puff of smoke from Yoshi's House
  { "SIDE EXIT", "SIDE EXIT ENABLER" },          // 8C Side exit enabler
  { "GHOST EXIT", "GHOST HOUSE EXIT AND DOOR" }, // 8D Ghost house exit sign and door
  { "WARP HOLE", "INVISIBLE WARP HOLE" },        // 8E Invisible "Warp Hole"
  { "SCALE PLAT", "SCALE PLATFORMS" },           // 8F Scale platforms
  { "GAS BUBBLE", "LARGE GREEN GAS BUBBLE" },    // 90 Large green gas bubble
  { "CHARGE CHUCK", "CHARGIN' CHUCK" },          // 91 Chargin' Chuck
  { "SPLIT CHUCK", "SPLITTIN' CHUCK" },          // 92 Splittin' Chuck
  { "BOUNCE CHUCK", "BOUNCIN' CHUCK" },          // 93 Bouncin' Chuck
  { "WHISTL CHUCK", "WHISTLIN' CHUCK" },         // 94 Whistlin' Chuck
  { "CHARGE CHUCK", "CHARGIN' CHUCK" },          // 95 Chargin' Chuck (upstream: Clappin' Chuck)
  { "UNUSED CHUCK", "UNUSED (CHARGIN' CHUCK)" }, // 96 Unused (Chargin' Chuck)
  { "PUNT CHUCK", "PUNTIN' CHUCK" },             // 97 Puntin' Chuck
  { "PITCH CHUCK", "PITCHIN' CHUCK" },           // 98 Pitchin' Chuck
  { "VOLC. LOTUS", "VOLCANO LOTUS" },            // 99 Volcano Lotus
  { "SUMO BRO", "SUMO BROTHER" },                // 9A Sumo Brother
  { "HAMMER BRO", "AMAZING FLYIN' HAMMER BRO" }, // 9B Amazing Flyin' Hammer Brother
  { "HAMMER PLAT", "HAMMER BROTHER'S BLOCKS" },  // 9C Flying gray blocks for the Hammer Brother
  { "BUBBLE", "SPRITE IN A BUBBLE" },            // 9D Sprite in a bubble
  { "BALL N CHAIN", "BALL 'N' CHAIN" },          // 9E Ball 'n' Chain
  { "BANZAI BILL", "BANZAI BILL" },              // 9F Banzai Bill
  { "BOWSER FIGHT", "BOWSER BATTLE ACTIVATOR" }, // A0 Bowser battle activator
  { "BOWLING BALL", "BOWSER'S BOWLING BALL" },   // A1 Bowser's "bowling ball"
  { "MECHA-KOOPA", "MECHA-KOOPA" },              // A2 Mecha-Koopa
  { "ROTATE PLAT", "ROTATING GRAY PLATFORM" },   // A3 Rotating gray platform
  { "SPIKE BALL", "FLOATING SPIKE BALL" },       // A4 Floating spike ball
  { "SPARKY", "WALL-FOLLOWING SPARKY" },         // A5 Wall-following Sparky/Fuzzy
  { "HOTHEAD", "HOTHEAD" },                      // A6 Hothead
  { "IGGY BALL", "IGGY'S BALL" },                // A7 Iggy's ball projectile
  { "BLARGG", "BLARGG" },                        // A8 Blargg
  { "REZNOR", "REZNOR" },                        // A9 Reznor
  { "FISHBONE", "FISHBONE" },                    // AA Fishbone
  { "REX", "REX" },                              // AB Rex
  { "WOODSPIKE DN", "WOODEN SPIKE, DOWN" },      // AC Wooden spike pointing down
  { "WOODSPIKE UP", "WOODEN SPIKE, UP" },        // AD Wooden spike pointing up
  { "FISHIN BOO", "FISHIN' BOO" },               // AE Fishin' Boo
  { "BOO BLOCK", "BOO BLOCK" },                  // AF Boo Block
  { "BOO STREAM", "REFLECTING BOO BUDDIES" },    // B0 Reflecting stream of Boo Buddies
  { "CREATE/EAT", "CREATING/EATING BLOCK" },     // B1 Creating/eating block
  { "FALL SPIKE", "FALLING SPIKE" },             // B2 Falling spike
  { "STATUE FIRE", "BOWSER STATUE FIREBALL" },   // B3 Bowser statue fireball
  { "GRINDER", "GRINDER ON THE GROUND" },        // B4 Grinder that moves on the ground
  { "UNUSED", "UNUSED" },                        // B5 Unused
  { "BOUNCE FIRE", "REFLECTING FIREBALL" },      // B6 Reflecting fireball
  { "CARROT TOP R", "CARROT TOP LIFT, RIGHT" },  // B7 Carrot Top Lift, upper right
  { "CARROT TOP L", "CARROT TOP LIFT, LEFT" },   // B8 Carrot Top Lift, upper left
  { "MESSAGE BOX", "MESSAGE (INFO) BOX" },       // B9 Info Box
  { "TIMED LIFT", "TIMED LIFT" },                // BA Timed Lift
  { "CASTLE BLOCK", "MOVING CASTLE BLOCK" },     // BB Moving castle block
  { "STATUE", "BOWSER STATUE" },                 // BC Bowser statue
  { "SLIDE KOOPA", "SLIDING KOOPA, NO SHELL" },  // BD Sliding Koopa (without shell)
  { "SWOOPER", "SWOOPER" },                      // BE Swooper
  { "MEGA MOLE", "MEGA MOLE" },                  // BF Mega Mole
  { "LAVA PLAT", "SINKING LAVA PLATFORM" },      // C0 Sinking gray platform on lava
  { "WINGED PLAT", "FLYING GRAY TURN BLOCKS" },  // C1 Flying gray turn blocks
  { "BLURP", "BLURP" },                          // C2 Blurp
  { "PORCU-PUFFER", "PORCU-PUFFER" },            // C3 Porcu-Puffer
  { "FALLING PLAT", "FALLING GRAY PLATFORM" },   // C4 Gray platform that falls
  { "BIG BOO BOSS", "BIG BOO BOSS" },            // C5 Big Boo Boss
  { "SPOTLIGHT", "DARK ROOM SPOTLIGHT" },        // C6 Spotlight/dark room sprite
  { "INVIS SHROOM", "INVISIBLE MUSHROOM" },      // C7 Invisible mushroom
  { "LIGHT SWITCH", "DARK ROOM LIGHT SWITCH" },  // C8 Light switch for dark room
};

const char *SpriteName(uint8 sprite) {
  return sprite < kSpriteName_Count ? kSpriteNames[sprite].name : NULL;
}

const char *SpriteFullName(uint8 sprite) {
  return sprite < kSpriteName_Count ? kSpriteNames[sprite].full : NULL;
}

#endif  // SMW_CHEATS
