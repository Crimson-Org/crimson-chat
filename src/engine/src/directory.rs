//! Public chats and people for the search field: the directories of public chats of the user's server and of others, the
//! server's directory of people, or the one chat or person that an address such as #room:example.org, @alice:example.org or a matrix.to link names. Chats the
//! user is already in, direct chats included, come from the chat list instead.

use std::{cmp::Reverse, collections::HashSet, time::Duration};

use futures_util::future::join_all;
use matrix_sdk::{
	Client, HttpResult, RoomState,
	config::RequestConfig,
	room_preview::RoomPreview,
	ruma::{
		MatrixToUri, MatrixUri, MxcUri, OwnedRoomId, OwnedRoomOrAliasId, OwnedServerName, OwnedUserId, RoomId, RoomOrAliasId,
		ServerName, UserId,
		api::client::directory::get_public_rooms_filtered::v3::Request as PublicRoomsRequest,
		directory::{Filter, PublicRoomsChunk, RoomTypeFilter},
		matrix_uri::MatrixId,
		room::{JoinRuleKind, JoinRuleSummary, RoomType},
	},
};
use serde_json::{Value, json};

use crate::{
	badges::is_left_behind,
	events::EventSink,
	media::describe_avatar,
	patience::explain_silence,
	rooms::{describe_room, send_membership_failure},
	search::find_everywhere,
	texts::gettext,
};

/// A chat named by the user, with the servers that know it
struct Address {
	id: OwnedRoomOrAliasId,
	via: Vec<OwnedServerName>,
}

impl Address {
	fn parse(text: &str) -> Option<Self> {
		let text = text.trim();
		if let Ok(id) = RoomOrAliasId::parse(text) {
			return Some(Self { id, via: Vec::new() });
		}
		let (id, via) = match MatrixToUri::parse(text) {
			Ok(uri) => (uri.id().clone(), uri.via().to_vec()),
			Err(_) => {
				let uri = MatrixUri::parse(text).ok()?;
				(uri.id().clone(), uri.via().to_vec())
			}
		};
		let id = match id {
			MatrixId::Room(id) => id.into(),
			MatrixId::RoomAlias(alias) => alias.into(),
			MatrixId::Event(id, _) => id,
			_ => return None,
		};

		Some(Self { id, via })
	}
}

/// The chat that the user is in or invited to and that an address or link names, which the chat list shows in place
/// of the chats whose name holds the text
pub fn known_room(client: &Client, text: &str) -> Option<OwnedRoomId> {
	let id = Address::parse(text)?.id;
	let is_named = |room: &matrix_sdk::Room| match id.as_str().starts_with('#') {
		true => {
			room.canonical_alias().is_some_and(|alias| alias.as_str() == id.as_str())
				|| room.alt_aliases().iter().any(|alias| alias.as_str() == id.as_str())
		}
		false => room.room_id().as_str() == id.as_str(),
	};
	client.rooms().into_iter().find(|room| room.state() != RoomState::Left && is_named(room))
		.map(|room| room.room_id().to_owned())
}

/// The person a user ID or a matrix.to or matrix: link names
fn parse_person(text: &str) -> Option<OwnedUserId> {
	let text = text.trim();
	if let Ok(id) = UserId::parse(text) {
		return Some(id);
	}
	let id = match MatrixToUri::parse(text) {
		Ok(uri) => uri.id().clone(),
		Err(_) => MatrixUri::parse(text).ok()?.id().clone(),
	};
	match id {
		MatrixId::User(id) => Some(id),
		_ => None,
	}
}

pub fn describe_person(id: &UserId, name: Option<&str>, avatar: Option<&MxcUri>) -> Value {
	let mut person = json!({"id": id.as_str(), "name": name.unwrap_or(id.localpart()), "preview": id.as_str(), "is-person": true});
	person["avatar"] = json!(describe_avatar(avatar));
	person
}

/// A person the user has no direct chat with yet, since the chat list already finds the others
fn is_new_person(client: &Client, id: &UserId) -> bool {
	client.user_id() != Some(id) && client.get_dm_room(id).is_none()
}

/// The person a typed name is on the user's own server, such as @carol:example.org for "carol", so a username
/// finds its person even when the server's directory only lists people who share a chat
fn person_on_own_server(client: &Client, text: &str) -> Option<OwnedUserId> {
	let server = client.user_id()?.server_name();
	UserId::parse(format!("@{}:{server}", text.to_lowercase())).ok().filter(|id| id.validate_strict().is_ok())
}

/// The person with their name from their profile, or None when the server says there is no such person. Many
/// servers only show the profiles of people who share a chat, so a typed whole ID still finds its person without a
/// name, while a guessed one does not
async fn find_person(client: &Client, id: OwnedUserId, is_typed: bool) -> Option<Value> {
	const NOT_FOUND: u16 = 404;

	match client.account().fetch_user_profile_of(&id).await {
		Ok(profile) => {
			let read = |field| profile.get(field).and_then(|value| value.as_str());
			Some(describe_person(&id, read("displayname"), read("avatar_url").map(<&MxcUri>::from)))
		}
		Err(error) if error.as_client_api_error().is_some_and(|api| api.status_code.as_u16() == NOT_FOUND) => None,
		Err(_) if is_typed => Some(describe_person(&id, None, None)),
		Err(_) => None,
	}
}

/// The people that match the text and that is_wanted lets through
pub async fn find_people(client: &Client, text: &str, is_wanted: impl Fn(&UserId) -> bool, events: &EventSink) -> Vec<Value> {
	const LIMIT: u64 = 20;

	// A whole user ID or link always finds its person, whose Send Message opens a direct chat that already exists
	if let Some(id) = parse_person(text) {
		let person = if client.user_id() != Some(&*id) { find_person(client, id, true).await } else { None };
		return person.into_iter().collect();
	}
	let named = person_on_own_server(client, text).filter(|id| is_wanted(id));
	let (named, response) = tokio::join!(
		async {
			match named {
				Some(id) => find_person(client, id, false).await,
				None => None,
			}
		},
		client.search_users(text, LIMIT)
	);
	let named_id = named.as_ref().and_then(|person| person["id"].as_str().map(str::to_owned));
	let results = response.map(|response| response.results).unwrap_or_else(|error| {
		events.log(&format!("the people could not be searched: {error}"));
		Vec::new()
	});
	let found = results
		.into_iter()
		.filter(|user| is_wanted(&user.user_id) && Some(user.user_id.as_str()) != named_id.as_deref())
		.map(|user| describe_person(&user.user_id, user.display_name.as_deref(), user.avatar_url.as_deref()));

	named.into_iter().chain(found).collect()
}

pub fn describe(id: &str, name: Option<&str>, alias: Option<&str>, topic: Option<&str>, members: u64, via: &[OwnedServerName],
	room_type: Option<&RoomType>) -> Value {
	let via: Vec<&str> = via.iter().map(|server| server.as_str()).collect();

	json!({
		"id": id,
		"name": name.or(alias).unwrap_or(id),
		"preview": topic.unwrap_or_default(),
		"members": members as i64,
		"topic": topic.unwrap_or_default(),
		"about": crate::markup::link_plain(topic.unwrap_or_default()),
		"is-open": true,
		"is-public": true,
		"is-space": room_type == Some(&RoomType::Space),
		"via": via,
		"address": alias.unwrap_or_default(),
	})
}

fn describe_chunk(chunk: &PublicRoomsChunk) -> Value {
	let alias = chunk.canonical_alias.as_ref().map(|alias| alias.as_str());
	let alias_server = chunk.canonical_alias.as_ref().map(|alias| alias.server_name());
	// The user's server may know nothing of a chat on another one, and new room IDs name no server
	let via: Vec<_> = alias_server.into_iter().chain(chunk.room_id.server_name()).map(ToOwned::to_owned).collect();

	let mut described = describe(chunk.room_id.as_str(), chunk.name.as_deref(), alias, chunk.topic.as_deref(),
		chunk.num_joined_members.into(), &via, chunk.room_type.as_ref());
	// The directory leaves out which spaces let their members straight in, and a request works for those too
	described["takes-requests"] = json!(matches!(chunk.join_rule, JoinRuleKind::Knock | JoinRuleKind::KnockRestricted));
	described["can-preview"] = json!(chunk.world_readable);
	described["avatar"] = json!(describe_avatar(chunk.avatar_url.as_deref()));
	described
}

/// Whether the user has to ask before they can join, which the members of some spaces need not
pub fn has_to_ask(client: &Client, rule: Option<&JoinRuleSummary>) -> bool {
	let is_member = |space: &OwnedRoomId| client.get_room(space).is_some_and(|space| space.state() == RoomState::Joined);

	match rule {
		Some(JoinRuleSummary::Knock) => true,
		Some(JoinRuleSummary::KnockRestricted(spaces)) => !spaces.allowed_room_ids.iter().any(is_member),
		_ => false,
	}
}

fn describe_preview(client: &Client, preview: &RoomPreview, via: &[OwnedServerName]) -> Value {
	let alias = preview.canonical_alias.as_ref().map(|alias| alias.as_str());

	let mut described = describe(preview.room_id.as_str(), preview.name.as_deref(), alias, preview.topic.as_deref(),
		preview.num_joined_members, via, preview.room_type.as_ref());
	described["takes-requests"] = json!(has_to_ask(client, preview.join_rule.as_ref()));
	described["can-preview"] = json!(preview.is_world_readable == Some(true));
	described["avatar"] = json!(describe_avatar(preview.avatar_url.as_deref()));
	described
}

/// One list of public chats to look in
struct Directory {
	/// None is the user's own server
	server: Option<OwnedServerName>,
	/// No text lists the biggest, to browse
	text: String,
}

impl Directory {
	/// Answers as a server does, and lists the public chats of all the servers it knows
	const EVERYWHERE: &str = "matrixrooms.info";

	/// Where to look for the text: the whole list of the server it names, the user's own server, and everywhere
	fn choose(text: &str, is_everywhere: bool) -> Vec<Self> {
		let named = ServerName::parse(text).ok().filter(|server| server.host().contains('.'));
		let everywhere = is_everywhere.then(|| ServerName::parse(Self::EVERYWHERE).ok()).flatten();
		let named = named.map(|server| Self { server: Some(server), text: String::new() });
		let own = Self { server: None, text: text.to_owned() };
		let everywhere = everywhere.map(|server| Self { server: Some(server), text: text.to_owned() });

		named.into_iter().chain([own]).chain(everywhere).collect()
	}
}

/// How many of the typed words the chat does not name, since some servers also find chats that hold only one of them
fn count_missing_words(chunk: &PublicRoomsChunk, text: &str) -> usize {
	let alias = chunk.canonical_alias.as_ref().map(|alias| alias.as_str());
	let parts = [chunk.name.as_deref(), alias, chunk.topic.as_deref()].map(Option::unwrap_or_default);
	let words = parts.join(" ").to_lowercase();

	text.to_lowercase().split_whitespace().filter(|word| !words.contains(word)).count()
}

/// What the directory lists, of one kind of room at a time, since one list of both would rank the many chats over the
/// few spaces
async fn find_listed(client: &Client, directory: &Directory, kind: RoomTypeFilter) -> HttpResult<Vec<PublicRoomsChunk>> {
	const LIMIT: u32 = 20;
	// What the user's own server found waits for the others, so nothing moves once it shows
	const LONGEST_WAIT_FOR_OTHERS: Duration = Duration::from_secs(5);

	let mut filter = Filter::new();
	filter.generic_search_term = (!directory.text.is_empty()).then(|| directory.text.clone());
	filter.room_types = vec![kind];
	let mut request = PublicRoomsRequest::new();
	request.filter = filter;
	request.limit = Some(LIMIT.into());
	request.server = directory.server.clone();
	let response = match &directory.server {
		Some(_) => {
			let hurried = RequestConfig::new().timeout(LONGEST_WAIT_FOR_OTHERS).disable_retry();
			client.send(request).with_request_config(hurried).await?
		}
		None => client.public_rooms_filtered(request).await?,
	};

	let mut chunks = response.chunk;
	chunks.sort_by_key(|chunk| count_missing_words(chunk, &directory.text));

	Ok(chunks)
}

/// The spaces and then the chats of every directory, each once. One that does not answer leaves the others
async fn find_in_directories(client: &Client, directories: &[Directory], events: &EventSink) -> Vec<Value> {
	let kinds = [RoomTypeFilter::Space, RoomTypeFilter::Default];
	let searches = kinds.iter().flat_map(|kind| {
		directories.iter().map(move |directory| async move {
			find_listed(client, directory, kind.clone()).await.unwrap_or_else(|error| {
				let server = directory.server.as_ref().map_or("the own server", |server| server.as_str());
				events.log(&format!("the public chats of {server} could not be searched: {error}"));
				Vec::new()
			})
		})
	});
	let found = join_all(searches).await;
	let mut listed = HashSet::new();
	let mut is_new = |chunk: &PublicRoomsChunk| {
		client.get_room(&chunk.room_id).is_none_or(|room| room.state() == RoomState::Left)
			&& listed.insert(chunk.room_id.clone())
	};

	let mut chunks: Vec<_> = found.iter().flatten().filter(|chunk| is_new(chunk)).collect();
	if directories.iter().all(|directory| directory.text.is_empty()) {
		chunks.sort_by_key(|chunk| Reverse(chunk.num_joined_members));
	}

	chunks.into_iter().map(describe_chunk).collect()
}

/// A server that cannot reach the one of the chat would be asked again for minutes
async fn look_up(client: &Client, address: &Address) -> matrix_sdk::Result<RoomPreview> {
	const LONGEST_WAIT: Duration = Duration::from_secs(15);

	tokio::time::timeout(LONGEST_WAIT, client.get_room_preview(&address.id, address.via.clone())).await
		.unwrap_or(Err(matrix_sdk::Error::Timeout))
}

/// Finds the one chat, space or person that a link or an address names, and answers with a "chat-found" event: the room
/// when the user is in it or invited, else what it is in "found", or else the reason
pub async fn open_link(client: Client, link: String, events: EventSink) {
	let known = known_room(&client, &link);
	let found = match (&known, Address::parse(&link), parse_person(&link)) {
		(Some(_), _, _) => None,
		(None, Some(address), _) => match look_up(&client, &address).await {
			Ok(preview) => Some(describe_preview(&client, &preview, &address.via)),
			Err(error) => {
				let message = events.plain(gettext("This link could not be opened.\nThe room may be private or gone."), error);
				return events.send(json!({"event": "chat-found", "request": link, "message": message}));
			}
		},
		(None, None, Some(person)) => find_person(&client, person, true).await,
		(None, None, None) => None,
	};
	// Another address of a chat the user is in is only known by the server's answer
	let known = known.or_else(|| {
		let id = RoomId::parse(found.as_ref()?["id"].as_str()?).ok()?;
		client.get_room(&id).filter(|room| room.state() != RoomState::Left).map(|_| id)
	});
	let answer = match (known, found) {
		(Some(id), _) => match client.get_room(&id) {
			// The list hides a chat that moved, so it cannot open from there
			Some(room) if !room.is_space() && is_left_behind(&room) => {
				json!({"event": "chat-found", "request": link, "found": [describe_room(&room).await]})
			}
			room => {
				let is_space = room.is_some_and(|room| room.is_space());
				json!({"event": "chat-found", "request": link, "room": id.as_str(), "is-space": is_space})
			}
		},
		(None, Some(found)) => json!({"event": "chat-found", "request": link, "found": [found]}),
		(None, None) => json!({"event": "chat-found", "request": link, "message": gettext("This link does not work.")}),
	};
	events.send(answer);
}

async fn find_rooms(client: &Client, text: &str, is_everywhere: bool, events: &EventSink) -> Vec<Value> {
	let Some(address) = Address::parse(text) else {
		return find_in_directories(client, &Directory::choose(text, is_everywhere), events).await;
	};
	match look_up(client, &address).await {
		Ok(preview) if preview.state.is_none_or(|state| state == RoomState::Left) => {
			vec![describe_preview(client, &preview, &address.via)]
		}
		Ok(_) => Vec::new(),
		Err(error) => {
			events.log(&format!("no chat was found at an address: {error}"));
			Vec::new()
		}
	}
}

/// Waits a moment for more typing first, since the worker aborts this search when the text changes again. No text
/// lists the biggest public spaces and chats, and no people or messages. What is found is sent as it is there, and a
/// "search-done" event follows all of it
pub async fn search(client: Client, text: String, is_everywhere: bool, events: EventSink) {
	const TYPING_PAUSE: Duration = Duration::from_millis(300);

	let term = text.trim();
	let send_directory = |rooms: Vec<Value>, people: Vec<Value>| {
		events.send(json!({"event": "directory", "text": text, "rooms": rooms, "people": people}));
	};

	if term.is_empty() {
		send_directory(find_rooms(&client, term, is_everywhere, &events).await, Vec::new());
	} else {
		let find_directory = async {
			tokio::time::sleep(TYPING_PAUSE).await;
			let (rooms, people) = tokio::join!(find_rooms(&client, term, is_everywhere, &events),
				find_people(&client, term, |id| is_new_person(&client, id), &events));
			send_directory(rooms, people);
		};
		tokio::join!(find_directory, find_everywhere(&client, &text, &events));
	}
	events.send(json!({"event": "search-done", "text": text}));
}

/// Opens the direct chat with the person, and makes one when there is none, so the app opens the chat this names
pub async fn start_chat(client: Client, person: String, events: EventSink) {
	let Ok(id) = UserId::parse(&person) else {
		return events.log(&format!("a direct chat named no person: {person}"));
	};
	let failure = gettext("The chat could not be started.\nCheck your connection and try again.");
	let room = match client.get_dm_room(&id) {
		Some(room) => Ok(room),
		None => {
			if let Some(message) = explain_silence(&client, &id, &failure).await {
				return send_membership_failure(&events, &person, &message);
			}
			client.create_dm(&id).await
		}
	};
	match room {
		Ok(room) => events.send(json!({"event": "chat-started", "person": person, "room": room.room_id().as_str()})),
		Err(error) => {
			let message = events.plain(failure, error);
			send_membership_failure(&events, &person, &message);
		}
	}
}
