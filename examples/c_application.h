/*
What the application and its two plugins agree on. Concordia does not know any
of this: it is the application's own contract.
*/
#pragma once

#include <concordia.h>

#define EXAMPLE_MAGIC        "com.example.magic"
#define EXAMPLE_DAMAGE_POINT "com.example.magic.damage"

/* The type of the hook point. Every hook on it has this type too. */
typedef int64 ExampleDamageFn(int64 damage);

/* How the application calls into the magic plugin. */
#define EXAMPLE_COMBAT_FUNCTIONS(F, I) F(I, int64, strike, const char *, weapon)

PROTEUS_INTERFACE_DEFINE(ExampleCombat, "com.example.combat", 1, 0, EXAMPLE_COMBAT_FUNCTIONS, PROTEUS_NO_TYPES)
