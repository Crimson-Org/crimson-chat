#pragma once

#include <gio/gio.h>

/* How the engine's events fill the lists that the window shows */
typedef gpointer (*ItemReader)(GVariant *fields);

/* The item keeps the fields it was read from, which tell whether a newer one says anything new */
gpointer read_item_fields(GVariant *fields, ItemReader read_item);
GPtrArray *read_items(GVariantDict *event, const char *key, ItemReader read_item);
/* The same for CrimsonRoom */
GPtrArray *read_listed(GVariantDict *event, const char *key);
void replace_listed(GListStore *list, GPtrArray *items);
/* Each change of a list arrives as splices, the same the engine made to its own list, and one event holds a whole
 * batch, so the list is never drawn with half of it */
void apply_splices(GListStore *store, GVariantDict *event, ItemReader read_item);
