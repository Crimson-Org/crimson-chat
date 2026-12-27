#include <math.h>

#include "app/preferences.h"
#include "wall/message-colors.h"


/* From a number of sRGB to how much light it stands for, and back */
static double to_light(double value) {
	return value <= 0.04045 ? value / 12.92 : pow((value + 0.055) / 1.055, 2.4);
}


static float from_light(double light) {
	return (float)(light <= 0.0031308 ? light * 12.92 : 1.055 * pow(light, 1 / 2.4) - 0.055);
}


static double measure_luminance(const GdkRGBA *color) {
	return 0.2126 * to_light(color->red) + 0.7152 * to_light(color->green) + 0.0722 * to_light(color->blue);
}


/* Mixes the color with as much black or white as gives it the luminance */
static GdkRGBA set_luminance(const GdkRGBA *color, double luminance) {
	double former = measure_luminance(color);
	double white = luminance > former ? (luminance - former) / (1 - former) : 0;
	double share = luminance > former ? 1 - white : luminance / former;

	return (GdkRGBA){from_light(to_light(color->red) * share + white), from_light(to_light(color->green) * share + white),
		from_light(to_light(color->blue) * share + white), 1};
}


MessageColors read_message_colors(void) {
	/* The words are dark on colors that are lighter than this together. Then either color gets at least so light, or at
	 * most so dark, that the words on it are easy to read */
	const double LIGHT = 0.25, LEAST_UNDER_DARK = 0.25, MOST_UNDER_WHITE = 0.18;
	const GdkRGBA WHITE = {1, 1, 1, 1}, DARK = {0, 0, 0, 0.87f};
	const MessageLook *look = &get_preferences()->messages;
	const char *const texts[MESSAGE_COLORS] = {look->start_color, look->end_color};
	double luminances[MESSAGE_COLORS], together = 0;
	MessageColors colors;

	for (int index = 0; index < MESSAGE_COLORS; index++) {
		GdkRGBA *color = &colors.stops[index].color;
		colors.stops[index].offset = (float)index / (MESSAGE_COLORS - 1);
		/* Only a file changed by hand holds no color */
		if (!gdk_rgba_parse(color, texts[index]))
			*color = (GdkRGBA){0, 0, 0, 1};
		luminances[index] = measure_luminance(color);
		together += luminances[index] / MESSAGE_COLORS;
	}
	gboolean is_light = together > LIGHT;
	colors.words = is_light ? DARK : WHITE;
	for (int index = 0; index < MESSAGE_COLORS; index++) {
		GdkRGBA *color = &colors.stops[index].color;
		if (is_light ? luminances[index] < LEAST_UNDER_DARK : luminances[index] > MOST_UNDER_WHITE)
			*color = set_luminance(color, is_light ? LEAST_UNDER_DARK : MOST_UNDER_WHITE);
	}
	return colors;
}
