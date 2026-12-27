#pragma once

#include "widgets/wavy-text.h"

/* Opens the corrections of the nearest wrong word, so nobody has to leave the keyboard to fix one */
#define SPELLING_FIX_KEY "<Control>period"

/* Marks the wrong words in the text, and offers the right ones in its menu */
void add_spell_check(CrimsonWavyText *wavy);
/* Looks at every text anew, after the dictionaries changed */
void check_spelling_again(void);
/* The words in this part of a text are right wherever they stand, such as the name of a person */
void trust_words(const GtkTextIter *start, const GtkTextIter *end);
