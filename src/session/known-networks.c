#include "lang/en.h"
#include "session/known-networks.h"
#include "session/model.h"

static const KnownRoom LIBERA_ROOMS[] = {{"#crimson", "icon:room-crimson"}, {NULL, NULL}};

/* Modern networks are those the ircv3.net network table shows with broad IRCv3 support, legacy ones are the largest
 * of the rest, and both groups go from most to fewest users on netsplit.de */
const KnownNetwork KNOWN_NETWORKS[] = {
	{"Libera.Chat", "irc.libera.chat", TEXT_LIBERA_ABOUT, "icon:server-libera", KNOWN_MODERN, IRC_TLS_PORT, TRUE,
		LIBERA_ROOMS},
	{"HybridIRC", "irc.hybridirc.com", TEXT_HYBRIDIRC_ABOUT, "icon:server-hybridirc", KNOWN_MODERN, IRC_TLS_PORT, TRUE, NULL},
	{"hackint", "irc.hackint.org", TEXT_HACKINT_ABOUT, "icon:server-hackint", KNOWN_MODERN, IRC_TLS_PORT, TRUE, NULL},
	{"Snoonet", "irc.snoonet.org", TEXT_SNOONET_ABOUT, "icon:server-snoonet", KNOWN_MODERN, IRC_TLS_PORT, TRUE, NULL},
	{"tilde.chat", "irc.tilde.chat", TEXT_TILDE_ABOUT, "icon:server-tilde", KNOWN_MODERN, IRC_TLS_PORT, TRUE, NULL},
	{"Ergo", "irc.ergo.chat", TEXT_ERGO_ABOUT, "icon:server-ergo", KNOWN_MODERN, IRC_TLS_PORT, TRUE, NULL},
	{"OFTC", "irc.oftc.net", TEXT_OFTC_ABOUT, "icon:server-oftc", KNOWN_LEGACY, IRC_TLS_PORT, TRUE, NULL},
	{"Undernet", "irc.undernet.org", TEXT_UNDERNET_ABOUT, "icon:server-undernet", KNOWN_LEGACY, PLAIN_PORT, FALSE, NULL},
	{"Rizon", "irc.rizon.net", TEXT_RIZON_ABOUT, "icon:server-rizon", KNOWN_LEGACY, IRC_TLS_PORT, TRUE, NULL},
	{"EFnet", "irc.efnet.org", TEXT_EFNET_ABOUT, "icon:server-efnet", KNOWN_LEGACY, PLAIN_PORT, FALSE, NULL},
	{"DALnet", "irc.dal.net", TEXT_DALNET_ABOUT, "icon:server-dalnet", KNOWN_LEGACY, IRC_TLS_PORT, TRUE, NULL},
	{"QuakeNet", "irc.quakenet.org", TEXT_QUAKENET_ABOUT, "icon:server-quakenet", KNOWN_LEGACY, PLAIN_PORT, FALSE, NULL},
	{"IRCnet", "open.ircnet.net", TEXT_IRCNET_ABOUT, "icon:server-ircnet", KNOWN_LEGACY, IRC_TLS_PORT, TRUE, NULL},
};
const guint KNOWN_NETWORK_COUNT = G_N_ELEMENTS(KNOWN_NETWORKS);


static const KnownNetwork *find_known_host(const char *host) {
	for (guint index = 0; host && index < KNOWN_NETWORK_COUNT; index++)
		if (g_ascii_strcasecmp(KNOWN_NETWORKS[index].host, host) == 0)
			return &KNOWN_NETWORKS[index];
	return NULL;
}


/* The well known network a server is, by the address the bouncer keeps for its networks or the account keeps */
const KnownNetwork *find_known_network(CrimsonNetwork *network) {
	if (network->bouncer_id)
		return find_known_host(g_hash_table_lookup(network->attributes, "host"));
	return find_known_host(network->session ? network->session->record->host : NULL);
}


/* A well known room of the network the server is, matched by the server's own rules for names */
const KnownRoom *find_known_room(CrimsonNetwork *network, const char *name) {
	const KnownNetwork *known = find_known_network(network);
	IrcState *state = get_network_state(network);
	IrcCasemap casemap = state ? state->casemap : CASEMAP_RFC1459;
	for (const KnownRoom *room = known ? known->default_rooms : NULL; room && room->name; room++)
		if (name && are_irc_names_equal(casemap, room->name, name))
			return room;
	return NULL;
}
