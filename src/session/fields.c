#include "session/fields.h"


char *read_text(GVariantDict *fields, const char *key) {
	const char *text = NULL;

	return g_variant_dict_lookup(fields, key, "&s", &text) ? g_strdup(text) : g_strdup("");
}


gint64 read_number(GVariantDict *fields, const char *key) {
	gint64 number = 0;

	g_variant_dict_lookup(fields, key, "x", &number);
	return number;
}


double read_real(GVariantDict *fields, const char *key) {
	double number = 0;

	g_variant_dict_lookup(fields, key, "d", &number);
	return number;
}


gboolean read_flag(GVariantDict *fields, const char *key) {
	gboolean flag = FALSE;

	g_variant_dict_lookup(fields, key, "b", &flag);
	return flag;
}


char **read_texts(GVariantDict *fields, const char *key) {
	g_autoptr(GVariant) list = g_variant_dict_lookup_value(fields, key, G_VARIANT_TYPE("av"));
	g_autoptr(GStrvBuilder) texts = g_strv_builder_new();
	gsize count = list ? g_variant_n_children(list) : 0;

	for (gsize index = 0; index < count; index++) {
		g_autoptr(GVariant) boxed = g_variant_get_child_value(list, index);
		g_autoptr(GVariant) text = g_variant_get_variant(boxed);
		if (g_variant_is_of_type(text, G_VARIANT_TYPE_STRING))
			g_strv_builder_add(texts, g_variant_get_string(text, NULL));
	}
	return g_strv_builder_end(texts);
}
