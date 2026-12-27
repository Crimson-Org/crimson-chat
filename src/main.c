/* Start Crimson Chat, a Matrix client as easy as Telegram */

#include "app/application.h"

int main(int argument_count, char **arguments) {
	return run_application(&APPLICATION_SETUP, argument_count, arguments);
}
