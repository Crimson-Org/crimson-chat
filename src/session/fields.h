#pragma once

#include <glib.h>

/* What an event of the engine holds under a key, or empty, 0 and FALSE for a key that is not there */
char *read_text(GVariantDict *fields, const char *key);
gint64 read_number(GVariantDict *fields, const char *key);
double read_real(GVariantDict *fields, const char *key);
gboolean read_flag(GVariantDict *fields, const char *key);
/* A list of texts, which arrives as av like every list the engine sends */
char **read_texts(GVariantDict *fields, const char *key);
