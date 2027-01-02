//! The Matrix side of Crimson Chat, on matrix-rust-sdk. The app calls the few functions below and hears back
//! through one event callback, so all networking, syncing and encryption stay here.
//! Every call becomes a command on one queue that a single task works through, so commands take effect in the
//! order the app made them, such as opening one chat and then another.

// The futures of matrix-sdk nest deeper than the compiler's default limit
#![recursion_limit = "256"]

mod activity;
mod access;
mod account;
mod addresses;
mod animation;
mod arrange;
mod arrivals;
mod badges;
mod browse;
mod compare;
mod compose;
mod confirmation;
mod create;
mod days;
mod deletions;
mod devices;
mod dictionaries;
mod directory;
mod distrust;
mod drafts;
mod edit_marks;
mod edits;
mod emoji;
mod emphasis;
mod events;
mod formatting;
mod forwards;
mod gifs;
mod hiding;
mod identity;
mod just_read;
mod kept;
mod length;
mod levels;
mod links;
mod media;
mod maps;
mod markdown;
mod markup;
mod members;
mod membership;
mod mentions;
mod notification_rules;
mod notifications;
mod patience;
mod people;
mod picture_rules;
mod packs;
mod pinned;
mod places;
mod polls;
mod preview;
mod quotes;
mod reads;
mod ready_row;
mod recovery;
mod refused;
mod rights;
mod search;
mod seen;
mod room_names;
mod rooms;
mod saved;
mod session;
mod share;
mod sending;
mod shown_rows;
mod shrink;
mod sign_in;
mod spaces;
mod splice;
mod spoilers;
mod statuses;
mod stickers;
mod suspension;
mod tables;
mod texts;
mod threads;
mod timeline;
mod typing;
mod unsent;
mod upgrade;
mod variant;
mod voice;
mod web;

use std::{
	collections::HashMap,
	ffi::{CStr, c_char, c_void},
	path::{Path, PathBuf},
	sync::Arc,
	time::Duration,
};

use futures_util::future::join_all;
use matrix_sdk::{
	AuthSession, Client, ClientBuildError, ClientBuilder, RefreshTokenError, SessionChange, SqliteCryptoStore,
	SqliteEventCacheStore, SqliteMediaStore, SqliteStateStore, SqliteStoreConfig, Synchronous, ThreadingSupport,
	authentication::oauth::{OAuthError, error::{BasicErrorResponseType, RequestTokenError}},
	config::{RequestConfig, StoreConfig},
	encryption::{BackupDownloadStrategy, EncryptionSettings},
	notification_settings::NotificationSettings,
	search_index::SearchIndexStoreKind,
	ruma::{
		EventId, MilliSecondsSinceUnixEpoch, OwnedEventId, OwnedRoomId, OwnedServerName, RoomId, RoomOrAliasId, ServerName, UInt,
		api::error::ErrorKind,
		presence::PresenceState,
	},
};
use glib::{Variant, prelude::ToVariant, translate::{IntoGlibPtr, ToGlibPtr, from_glib_none}};
use matrix_sdk_common::cross_process_lock::CrossProcessLockConfig;
use matrix_sdk_crypto::{CollectStrategy, DecryptionSettings, TrustRequirement};
use matrix_sdk_ui::sync_service::{State, SyncService};
use serde::Deserialize;
use serde_json::json;
use tokio::{
	runtime::Runtime,
	sync::{
		Notify,
		mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel},
		oneshot::{self, error::TryRecvError},
		watch,
	},
	task::{JoinHandle, JoinSet},
};

use crate::{
	drafts::Slot,
	emphasis::Change,
	events::{EventCallback, EventSink},
	notification_rules::RuleChange,
	picture_rules::{PictureConfig, Previews},
	rooms::PickedList,
	session::{KeptKeys, SavedTokens, SessionFiles},
	texts::gettext,
	timeline::OpenTimeline,
	voice::{Scene, Views, call::{Media, VoiceChat, Volumes}, desk::{Choices, Desk, LazyDesk}, pictures::Gallery},
};

pub struct Engine {
	runtime: Runtime,
	commands: UnboundedSender<Command>,
	events: EventSink,
	media: Media,
}

/// What the app asks of the engine, read from an `a{sv}` whose "command" names the kind, with the other fields as
/// named here
#[derive(Deserialize)]
#[serde(tag = "command", rename_all = "kebab-case", rename_all_fields = "kebab-case")]
enum Command {
	/// Asks how the server signs people in, which a "server" event answers
	CheckServer { server: String },
	/// Signs in with a password, on a server without its own sign in page. An empty server takes the one in a user
	/// ID such as @alice:example.org
	SignIn { server: String, user: String, password: String },
	/// Signs in on the page that the server names in the browser, or makes a new account there when "create" is true
	SignInOnWeb {
		server: String,
		#[serde(default)]
		create: bool,
	},
	/// Stops waiting for the browser
	CancelSignIn,
	/// The sign in with this number worked, which counts only while it is still the current one, since the user may
	/// have cancelled or started another in the meantime
	#[serde(skip)]
	SignedIn { client: Client, passphrase: String, attempt: u64 },
	SignOut,
	/// The server no longer knows the session, so the account is gone from this device
	#[serde(skip)]
	Forget,
	/// Closes the open chat and opens this one, or none for an empty room, or the thread under the message whose
	/// event ID "thread" names. `open` numbers each opening, and its timeline and history events carry it, so the
	/// app can drop the events of a chat it already left
	OpenRoom { room: String, thread: String, open: i64 },
	/// Keeps what the user wrote in a chat, or in the thread "thread" names, with the message it answers or, when
	/// "is-edit", replaces. "slot" tells which of their messages it is. A "draft" event brings back each but the one in a
	/// window when the chat opens again
	SaveDraft {
		room: String,
		#[serde(default)]
		thread: String,
		text: String,
		#[serde(default)]
		target: String,
		#[serde(default)]
		is_edit: bool,
		slot: Slot,
	},
	/// Puts the message of a window that closed back in the box of its chat or thread, which a "words-returned" event
	/// tells
	LeaveWindow { room: String, thread: String },
	/// Loads the message that a draft of the open chat answers or replaces, which a late "draft" event brings
	LoadTarget { event_id: OwnedEventId, open: i64 },
	/// Shows the messages of a chat the user is not in, in place of the open chat
	OpenPreview { room: String, open: i64 },
	/// Loads a page of older messages into the open chat
	LoadOlder,
	/// Loads a page of newer messages into a part of the chat apart from its end
	LoadNewer,
	/// Loads the open chat around the message, or at its end for an empty ID. When that takes the place of what the
	/// chat shows, or the message is nowhere, a "part" event says so with this `open`, which then numbers the chat
	ShowPart { event_id: String, open: i64 },
	/// Names the first message of the open chat from this moment on, or else its last one, in a "day-found" event with
	/// this `open`
	FindDay { time: i64, open: i64 },
	/// The user went elsewhere before that part or day was there
	StopPart,
	#[serde(skip)]
	ShowApart { timeline: Arc<matrix_sdk_ui::Timeline>, open: i64, attempt: u64, hold: Option<RowsHold> },
	/// Opens or closes the run of changes that holds the row with this ID
	ToggleRun { id: String },
	/// Names the kinds of change that every chat shows between its messages
	ShowChanges { kinds: Vec<timeline::ChangeKind> },
	/// Names those who read each message of the open chat, or marks the user's own messages that someone read
	ShowReaders { are_named: bool },
	/// Previews the links in chats that the server can read, and in encrypted ones, and shows a GIF for its address
	PreviewLinks { in_open: bool, in_encrypted: bool, shows_gifs: bool, shows_maps: bool },
	/// Asks what the web page says about itself, which a "link" event answers
	LoadLink { url: String },
	/// Sends a text message to a chat, or the thread "thread" names, as an answer to the message with the event ID in
	/// "reply-to" when it has one
	SendText {
		room: String,
		thread: String,
		text: String,
		#[serde(default)]
		reply_to: String,
	},
	/// Tells in a "message-preview" event how the text would look in the chat
	PreviewMessage { room: String, text: String },
	/// Sends a sticker of the user's own or of a pack to the open chat, as an answer to the message in "reply-to" if any
	SendSticker {
		code: String,
		#[serde(default)]
		reply_to: String,
	},
	/// Loads the files of a spelling dictionary, whose address lacks only their endings, into the folder, which a
	/// "dictionary" event answers
	LoadDictionary { language: String, address: String, folder: String },
	/// Lists a page of the GIFs that the text finds, counted from 1, in a "gifs" event
	FindGifs { text: String, page: i64 },
	/// Sends a GIF that the text found to the open chat, as SendSticker does
	SendGif {
		code: String,
		text: String,
		#[serde(default)]
		reply_to: String,
	},
	/// Makes a sticker of the user's own of a picture on this computer
	AddStickerFile { path: String },
	/// Makes the sticker of a message in the open chat one of the user's own
	AddSentSticker { event_id: String },
	RemoveSticker { code: String },
	/// Makes a custom emoji of a message in the open chat, by the request of its picture, one of the user's own
	AddSentEmoji { event_id: String, picture: String },
	/// Takes away the user's own emoji that the text stands for
	RemoveEmoji { text: String, open: i64 },
	/// Offers the pack of stickers and emoji in every chat, or only where it belongs
	SetPackEverywhere { room: String, key: String, is_everywhere: bool, open: i64 },
	/// Sends a poll to the chat it names
	CreatePoll(polls::NewPoll),
	/// Sends a place to the chat it names
	SendPlace(places::NewPlace),
	/// Votes for an answer in a poll of the open chat, or takes the vote back
	Vote { event_id: String, answer: String },
	EndPoll { event_id: String },
	/// Ends the live location that the user shares in the chat, from whichever device
	StopSharing { room: String },
	/// Pins a message of the open chat for everyone, or takes the pin away
	SetPinned { event_id: String, is_pinned: bool },
	/// Sends a message of the open chat to another chat too
	Forward { event_ids: Vec<String>, room: String },
	/// Answers a message of any chat or thread, such as from its notification, and marks it read. When the user has to do
	/// something first, the text goes to the draft there and a "message-blocked" event tells why
	Answer { room: String, thread: String, event_id: String, text: String, is_private: bool },
	/// Sends a message that did not go out again, or takes one that is not sent yet out of the chat
	ResolveUnsent { room: String, transaction: String, is_retry: bool },
	/// Lists the chats the user can write in whose name holds the text, which a "targets" event brings
	FindTargets { text: String },
	/// The ID is of a person, a chat or a space, and an empty room stands for Saved Messages
	Share { id: String, name: String, room: String },
	/// The ID is of a person, a chat or a space, or the address of a chat. With an event ID the link is to that message of
	/// the chat. A "message-link" event answers
	CopyLink { id: String, via: Vec<String>, event_id: String },
	/// Lets anyone with the link into a chat, and then answers as `CopyLink` does
	LetInByLink { room: String },
	/// Finds the messages of a chat that hold the words, which a "found-messages" event brings
	FindMessages { room: String, text: String },
	/// Keeps a chat at the top of the list on every device
	SetFavourite { room: String, is_favourite: bool },
	/// Moves a chat to the low priority chats on every device
	SetLowPriority { room: String, is_low_priority: bool },
	/// Marks a read chat as unread, to come back to it
	MarkUnread { room: String },
	/// Follows a person for their page, as a member of the room or without one, with "person" events and one "shared-rooms"
	FollowPerson { room: String, person: String },
	ForgetPerson,
	ChangePerson { room: String, person: String, change: people::PersonChange, reason: String },
	SetRole { room: String, person: String, role: levels::Role },
	/// Tells the people who run the server about a person, a room or space, or a message
	ReportPerson { person: String, reason: String },
	ReportRoom { room: String, reason: String },
	ReportMessage { room: String, event_id: String, reason: String },
	/// Changes how a chat looks to everyone. An empty path takes the picture away
	SetRoomName { room: String, name: String },
	SetRoomTopic { room: String, topic: String },
	SetRoomPicture { room: String, path: String },
	SetOwnName { name: String },
	SetOwnPicture { path: String },
	/// Lists the devices the account is signed in on with "devices" events, and what the account offers with "account"
	/// events, until the list no longer shows
	FollowDevices,
	ForgetDevices,
	SignOutDevice { device: String, password: String },
	/// Names the server's own page for the account in an "account-page" event
	OpenAccountPage,
	ChangePassword { old: String, new: String },
	/// Whether anyone may invite the user, or nobody
	SetTakesInvites { takes_invites: bool },
	/// In which chats the pictures of others show before the user asks for them, on every device of the account
	SetPicturePreviews { previews: Previews },
	/// Whether others see the user as online, idle or neither. Until the app tells, they see neither
	SetPresence { presence: PresenceState },
	/// How the sound of voice chats is cleaned, and what opens the microphone
	ChooseVoice(Choices),
	/// Joins the voice chat of the room, and leaves the one before. "call-state" events tell how it goes, "call-people" who
	/// is there and "call-talking" who talks. The others hear of a new one
	JoinCall { room: String, call: i64, is_muted: bool, volumes: Volumes },
	/// Turns down the call of a "call-ring" event
	DeclineCall { room: String, ring: OwnedEventId },
	LeaveCall,
	SetMuted { is_muted: bool },
	/// Shows the others what voice_send_picture gets, or not any more
	Show { scene: Scene, is_on: bool },
	/// How large each camera and screen shows now, by the names of "call-people", and the others not at all
	SetViews { views: Views },
	/// How loud the person is in every voice chat from now on, where 1 leaves them as they are
	SetPersonVolume { user: String, volume: f32 },
	/// Whether an invite shows the picture of its chat
	SetInvitePictures { are_shown: bool },
	/// Shows or hides the pictures of one message
	ChoosePicture { event_id: String, is_shown: bool },
	/// Compares emoji with another device, or with whichever answers for an empty ID, in "verification" events
	StartVerification { device: String },
	/// Asks a person to compare emoji
	ConfirmPerson { person: String, name: String },
	/// Brings every message of a chat, where otherwise only the last of several may come
	#[serde(skip)]
	FollowChat(OwnedRoomId),
	AnswerVerification { is_yes: bool },
	/// Asks who has read a message of the open chat, which a "readers" event answers with up to this many of them
	FindReaders { event_id: String, most: usize },
	/// Finds the people in the chat that a typed @name may mean, which a "mentionable" event answers
	FindMentionable { room: String, text: String },
	/// Replaces the text of one of the user's own messages in the chat, or the thread "thread" names
	Edit {
		room: String,
		thread: String,
		event_id: String,
		text: String,
	},
	/// Deletes these messages of the chat, where an empty reason is none
	Redact { room: String, event_ids: Vec<String>, reason: String },
	/// Loads the media of a message by the request its item named, which a "media" event with the bytes answers
	LoadMedia { request: String },
	/// Writes the whole file of a message's media to the path
	SaveMedia { request: String, path: String },
	/// Saves the file in the folder, under another name when a file there has this one
	DownloadMedia { request: String, folder: PathBuf, name: String },
	/// Sends files to a chat, with words under the last one
	SendFiles(media::OutgoingFiles),
	/// Hands over the file of this number, which SendFiles waits for, or none when it cannot be read or the user took it
	/// back
	GiveFile { number: i64, file: Option<media::OutgoingFile> },
	/// Shows only the chats whose name holds the text, or every chat for an empty text
	FilterRooms { text: String, is_searching: bool },
	/// Shows only the chats of this top-level space, or the chats in no space for an empty space
	ShowSpace { space: String },
	/// Moves a space to its place among the user's spaces, which stand in this order from now on
	MoveSpace { space: String, order: Vec<String> },
	/// Lists what is in a space the user is not in, in a "space-preview" event, or stops that for an empty space
	PreviewSpace { space: String },
	/// Shows the list that holds the room, and names it in a "space-shown" event
	RevealRoom { room: String },
	/// Accepts an invite, or joins a room by its ID or address, asking the servers in "via" when the user's own
	/// server does not know it
	JoinRoom {
		room: String,
		#[serde(default)]
		via: Vec<String>,
	},
	/// Asks those in a chat to let the user in
	AskToJoin {
		room: String,
		#[serde(default)]
		via: Vec<String>,
	},
	/// Lists the user's groups whose name holds the text in a "space-chats" event
	FindSpaceChats { space: String, text: String },
	/// Puts a chat in the space, or takes it out, where "text" is what the shown list was asked for
	SetInSpace { space: String, room: String, is_inside: bool, text: String },
	/// Changes who can join and find a chat and what they may read and do there, after which "access" and "listing" events say how it is
	SetEntry { room: String, entry: access::Entry },
	SetHistory { room: String, history: access::History },
	SetAddress { room: String, name: String },
	SetListed { room: String, is_listed: bool },
	SetRight { room: String, right: levels::Right, role: levels::Role },
	Encrypt { room: String },
	/// Moves the chat to a new room of the newest version
	Upgrade { room: String },
	/// Looks for public chats whose name or topic holds the text and people whose name holds it, or the chat or
	/// person the text names by address. Looks through the chats of every server when is_everywhere says so
	SearchDirectory { text: String, is_everywhere: bool },
	/// Opens the direct chat with the person of this user ID, making it when there is none
	StartChat { person: String },
	OpenSavedMessages,
	/// Finds what a matrix.to or matrix: link names
	OpenLink { link: String },
	/// Declines an invite, or leaves a room
	LeaveRoom { room: String },
	/// Declines the invite and tells the people who run the server about it and whoever sent it
	ReportInvite { room: String, reason: String },
	/// Lists the people in a chat and those invited to it in a "members" event, and again on each change, until the list
	/// of this number is of another chat or forgotten
	LoadMembers { list: i64, room: String },
	/// Lists only the members whose name or ID holds the text, and everyone for an empty one
	FindMembers { list: i64, text: String },
	/// Lists further members, after a "members" event said there are more
	MoreMembers { list: i64 },
	/// Follows who of these is online, in place of those before, such as the members in view
	WatchMembers { list: i64, people: Vec<String> },
	ForgetMembers { list: i64 },
	/// Tells how a chat is set in "access" events, until ForgetInfo
	FollowAccess { room: String },
	/// Lists the files or threads of a chat, the newest first, in "browsed" events with the same number, until
	/// ForgetBrowsed or ForgetInfo
	Browse { room: String, collection: browse::Collection, open: i64 },
	/// Lists the versions of an edited message in the same way
	BrowseEdits { room: String, event_id: String, open: i64 },
	BrowseMore,
	ForgetBrowsed,
	/// Stops following the chat that FollowAccess and Browse named
	ForgetInfo,
	/// Lists the people the user may invite to a chat whose name holds the text in an "invitees" event, the people
	/// they chat with for an empty text
	FindInvitees { room: String, text: String },
	/// Invites a person by user ID to a chat, after which a "members" event lists them
	Invite { room: String, person: String },
	/// Changes what notifies on every device, after which a "notification-rules" event says how it is: all messages of a
	/// chat, only mentions, nothing, or as usual for its kind
	SetRoomMode { room: String, mode: notification_rules::Mode },
	/// Whether each message of a chat between two people, or of a larger chat, notifies
	SetKindNotifies { is_direct: bool, notifies: bool },
	SetOccasionNotifies { occasion: notification_rules::Occasion, notifies: bool },
	/// A word that notifies like a mention, or no longer does
	SetKeyword { word: String, is_added: bool },
	/// Makes a group, or a space when "is-space", inside the space "space" names, and a "room-created"
	/// event names it
	CreateRoom {
		name: String,
		#[serde(default)]
		is_space: bool,
		#[serde(default)]
		space: String,
	},
	/// Adds the user's reaction with this key to a message of the open chat, or takes it back
	ToggleReaction {
		event_id: String,
		key: String,
	},
	/// Lists who reacted to a message of the open chat in a "reactors" event
	ListReactors { event_id: String },
	/// Marks the open chat read up to its newest message, once the user has seen it. A private mark clears the unread
	/// counts on the devices of the user and tells nobody else
	MarkRead { is_private: bool },
	/// Moves the line above the new messages below what the user saw of the open chat
	MoveNewLine,
	/// Marks a chat read up to its newest message from the chat list
	MarkRoomRead { room: String, is_private: bool },
	/// Tells the others in the chat whether the user is writing
	Typing { room: String, is_typing: bool },
	/// Opens the older history of a new device with the recovery key, which the user typed
	Recover { key: String },
	/// Sends the recovery key that this computer keeps, for the user to write down
	ShowRecoveryKey,
	/// Replaces a recovery key that this computer does not have
	MakeRecoveryKey,
	/// Gives an account whose recovery key is lost a new one, with the password on a server without a page to approve it
	StartOver { password: String },
	CallOffStartOver,
	/// Ends syncing, then answers, so the app knows no event comes after it
	#[serde(skip)]
	Stop(oneshot::Sender<()>),
}

/// Everything the command task owns, so no lock is needed
struct Worker {
	events: EventSink,
	media: Media,
	call: Option<VoiceChat>,
	forgotten_calls: LatestTask,
	files: SessionFiles,
	commands: UnboundedSender<Command>,
	/// What others see, or None until the app says
	presence: Option<PresenceState>,
	presence_change: LatestTask,
	active: Option<Active>,
	open: Option<OpenTimeline>,
	actions: JoinSet<()>,
	shown: watch::Sender<shown_rows::Shown>,
	directory_search: LatestTask,
	invitee_search: LatestTask,
	mention_search: LatestTask,
	gif_search: LatestTask,
	message_search: LatestTask,
	/// Finds the part of the open chat that the user goes to
	part_search: LatestTask,
	space_chats: LatestTask,
	/// Goes back through a chat for its files or threads, or through the edits of a message, further on each notice of
	/// browse_more
	browsing: LatestTask,
	browse_more: Arc<Notify>,
	/// By the number that the app gave each list
	member_lists: HashMap<i64, MemberList>,
	reader_search: LatestTask,
	reactor_search: LatestTask,
	/// Keeps the page of a person up to date while it shows
	person: LatestTask,
	devices: LatestTask,
	/// Waits for the user to confirm each device that goes, by its ID
	device_sign_outs: HashMap<String, LatestTask>,
	/// Tells how the chat whose info shows is set
	access: LatestTask,
	joinable_rooms: LatestTask,
	/// The same for the space whose info is open, when the list shows another
	info_rooms: LatestTask,
	space_preview: LatestTask,
	/// Shows the chat that the user reads before they join, and gets its requests for older rows
	preview: LatestTask,
	preview_requests: Option<UnboundedSender<shown_rows::Request>>,
	server_check: LatestTask,
	/// Waits for the server, and for the browser to come back from its sign in page
	signing_in: LatestTask,
	/// The end of the last action on each thing, such as a chat, so the next one on it waits its turn
	turns: HashMap<String, oneshot::Receiver<()>>,
	/// The files to send that the app still reads, by their numbers
	reading: HashMap<i64, UnboundedSender<Option<media::OutgoingFile>>>,
}

/// The members of a chat for one of the places in the app that list them, and which of them it lists
#[derive(Default)]
struct MemberList {
	query: watch::Sender<members::MemberQuery>,
	task: LatestTask,
	watch: Option<statuses::Watch>,
}

/// Keeps a chat from showing its rows until it ends, however that comes
struct RowsHold {
	requests: UnboundedSender<shown_rows::Request>,
	/// Whether the line above the new messages is in the chat
	has_line: bool,
}

impl RowsHold {
	async fn open_at_line(&mut self, timeline: &matrix_sdk_ui::Timeline) {
		// It never comes when all that is new has no row, such as the end of a poll
		self.has_line = timeline::shows_new_line(timeline).await;
	}
}

impl Drop for RowsHold {
	fn drop(&mut self) {
		// The chat may have closed since, and then nobody waits for its rows
		drop(self.requests.send(shown_rows::Request::First { are_new: self.has_line }));
	}
}

/// A task that a newer one of its kind replaces, such as a search while the user types. Each start has its own
/// number, so a task that answers through the command queue can tell whether it is still the current one
#[derive(Default)]
struct LatestTask {
	task: Option<JoinHandle<()>>,
	started: u64,
}

impl LatestTask {
	fn next_number(&self) -> u64 {
		self.started + 1
	}

	fn replace(&mut self, task: impl Future<Output = ()> + Send + 'static) {
		self.abort();
		self.started += 1;
		self.task = Some(tokio::spawn(task));
	}

	fn abort(&mut self) {
		if let Some(task) = self.task.take() {
			task.abort();
		}
	}

	/// Aborts the task and waits until it let go of all it held, such as the files of an account
	async fn end(&mut self) {
		if let Some(task) = self.task.take() {
			task.abort();
			// An aborted task always answers with an error
			let _ = task.await;
		}
	}

	/// Whether the task with this number is still the current one, which then ends
	fn finish(&mut self, number: u64) -> bool {
		let is_current = number == self.started && self.task.is_some();
		if is_current {
			self.task = None;
		}
		is_current
	}
}

/// A signed in account while it syncs
struct Active {
	client: Client,
	sync: Arc<SyncService>,
	room_filter: watch::Sender<rooms::RoomFilter>,
	moved_spaces: watch::Sender<spaces::MovedSpaces>,
	known_rooms: spaces::KnownRooms,
	tasks: Vec<JoinHandle<()>>,
	recent: timeline::RecentTimelines,
	/// What notifies, kept up to date with the server while the account syncs
	rules: NotificationSettings,
	verifier: devices::Verifier,
	statuses: statuses::Statuses,
	recovery_setup: recovery::Setup,
	/// A start over of recovery goes on for as long as this is kept
	start_over: Option<oneshot::Sender<()>>,
}

impl Active {
	fn follow_joinable_rooms(&self, space: OwnedRoomId, events: &EventSink) -> impl Future<Output = ()> + use<> {
		spaces::follow_joinable_rooms(self.client.clone(), space, self.room_filter.clone(), self.known_rooms.clone(), events.clone())
	}

	async fn stop(self, events: &EventSink) {
		const LONGEST_SETUP: Duration = Duration::from_secs(10);
		drop(self.start_over);
		for task in self.tasks {
			task.abort();
		}
		// A change of recovery runs in a task of its own, since half of one leaves the account without a key
		if tokio::time::timeout(LONGEST_SETUP, self.recovery_setup.lock()).await.is_err() {
			events.log("the account stopped while recovery was still being changed");
		}
		self.verifier.stop();
		self.sync.stop().await;
	}
}

fn send_state(events: &EventSink, state: &str, client: Option<&Client>) {
	let user = client.and_then(Client::user_id).map(|id| id.to_string()).unwrap_or_default();
	events.send(json!({"event": "state", "state": state, "user": user}));
}

/// New messages wait for the disk to confirm each write, which takes long on a busy one. Only the encryption keys are
/// worth that wait, since a power cut undoes no more than the last writes of the others
async fn open_stores(folder: &Path, passphrase: &str) -> Result<StoreConfig, ClientBuildError> {
	let safe = SqliteStoreConfig::new(folder).passphrase(Some(passphrase));
	let fast = safe.clone().synchronous(Synchronous::Normal);
	let (keys, state, messages, media) = tokio::try_join!(
		SqliteCryptoStore::open_with_config(&safe),
		SqliteStateStore::open_with_config(&fast),
		SqliteEventCacheStore::open_with_config(&fast),
		SqliteMediaStore::open_with_config(&fast),
	)?;

	Ok(StoreConfig::new(CrossProcessLockConfig::SingleProcess)
		.crypto_store(keys)
		.state_store(state)
		.event_cache_store(messages)
		.media_store(media))
}

async fn client_builder(store: &Path, passphrase: &str) -> Result<ClientBuilder, ClientBuildError> {
	// Servers name a device after the system that its app says it runs on
	const USER_AGENT: &str = "Crimson Chat/1.0 (Linux; x86_64)";
	let stores = open_stores(store, passphrase).await?;

	Ok(Client::builder()
		.user_agent(USER_AGENT)
		.store_config(stores)
		// The desktop never runs the app twice
		.cross_process_store_config(CrossProcessLockConfig::SingleProcess)
		.search_index_store(SearchIndexStoreKind::EncryptedDirectory(store.join("search"), passphrase.to_owned()))
		// A chat whose newest events are no messages still shows its last message
		.with_enable_automatic_back_pagination(true)
		.handle_refresh_tokens()
		// The keys of new messages wait until the library has looked up everyone's devices, and it would try that for 15
		// minutes on a busy server
		.request_config(RequestConfig::short_retry())
		// A device that its owner never confirmed may be anyone's, so it neither gets messages nor passes as its owner.
		// Older messages from a backup do not say which device wrote them
		.with_room_key_recipient_strategy(CollectStrategy::IdentityBasedStrategy)
		.with_decryption_settings(DecryptionSettings {
			sender_device_trust_requirement: TrustRequirement::CrossSignedOrLegacy,
		})
		.with_encryption_settings(EncryptionSettings {
			auto_enable_cross_signing: true,
			backup_download_strategy: BackupDownloadStrategy::AfterDecryptionFailure,
			// Recovery sets up the backup together with the key that guards it, and two setups at once would race
			auto_enable_backups: false,
		})
		// Thread replies live in their threads, so their receipts and unread counts are kept per thread
		.with_threading_support(ThreadingSupport::Enabled { with_subscriptions: false }))
}

fn send_sign_in_failure(events: &EventSink, message: &str) {
	events.send(json!({"event": "sign-in-failed", "message": message}));
}

fn parse_servers(names: &[String]) -> Vec<OwnedServerName> {
	names.iter().filter_map(|name| ServerName::parse(name).ok()).collect()
}

fn describe_join_error(error: &matrix_sdk::Error, events: &EventSink) -> String {
	let reason = match error.client_api_error_kind() {
		Some(ErrorKind::Forbidden { .. }) => gettext("Only invited people can join."),
		Some(ErrorKind::NotFound) => gettext("No room has this address."),
		Some(ErrorKind::LimitExceeded { .. }) => gettext("Too many attempts.\nWait a minute and try again."),
		_ => return events.explain(gettext("Could not join."), error),
	};
	events.plain(reason, error)
}

/// The server no longer knows the session, so the account is gone from this device
fn end_session(events: &EventSink, commands: &UnboundedSender<Command>) {
	events.send(json!({"event": "signed-out", "message": gettext("Your session ended.\nSign in again.")}));
	if commands.send(Command::Forget).is_err() {
		events.log("the engine stopped before the old account could be removed");
	}
}

/// A server that turns the refresh token down, such as when the device was signed out elsewhere, answers each sync
/// with 401, which matrix-sdk takes for a passing fault, so the sync service goes offline and retries without
/// end. Synapse answers a replaced password refresh token with M_FORBIDDEN, and the sign in service a lost token with
/// invalid_grant, or invalid_client when it forgot the app as well. Asking for a refresh each time it goes offline
/// tells these apart, and a server that keeps failing in other ways only delays the answer
async fn is_session_rejected(client: &Client) -> bool {
	const LONGEST_REFRESH: Duration = Duration::from_secs(30);
	match tokio::time::timeout(LONGEST_REFRESH, client.refresh_access_token()).await {
		Ok(Err(RefreshTokenError::MatrixAuth(error))) => {
			matches!(error.client_api_error_kind(), Some(ErrorKind::UnknownToken(_) | ErrorKind::Forbidden { .. }))
		}
		Ok(Err(RefreshTokenError::OAuth(error))) => matches!(&*error,
			OAuthError::RefreshToken(RequestTokenError::ServerResponse(answer))
				if matches!(answer.error(), BasicErrorResponseType::InvalidGrant | BasicErrorResponseType::InvalidClient)),
		_ => false,
	}
}

/// Reports the sync state, and recovers from what the sync service leaves to the app: an error stops it, a failed
/// send turns the send queue off, and a session the server turned down never comes back
async fn follow_sync_state(sync: Arc<SyncService>, client: Client, statuses: statuses::Statuses, events: EventSink,
	commands: UnboundedSender<Command>) {
	const FIRST_RETRY: Duration = Duration::from_secs(1);
	const LAST_RETRY: Duration = Duration::from_secs(60);
	let mut retry = FIRST_RETRY;
	let mut states = sync.state();
	// The state may have changed before this task started, so the current one comes first
	let mut next = Some(states.get());
	while let Some(state) = next.take() {
		let name = match state {
			State::Idle => "idle",
			State::Running => "online",
			State::Terminated => "stopped",
			State::Error(_) => "error",
			State::Offline => "offline",
		};
		if !matches!(state, State::Running) {
			statuses.lose_touch();
		}
		send_state(&events, name, Some(&client));
		match state {
			State::Running => retry = FIRST_RETRY,
			State::Error(error) => {
				events.log(&format!("syncing stopped and starts again in {} s: {error}", retry.as_secs()));
				tokio::time::sleep(retry).await;
				retry = (retry * 2).min(LAST_RETRY);
				sync.start().await;
			}
			State::Offline if is_session_rejected(&client).await => return end_session(&events, &commands),
			_ => {}
		}
		next = states.next().await;
	}
}

/// Gives a new device the room keys that the user's session before it left here
async fn restore_kept_keys(client: Client, files: SessionFiles, events: EventSink) {
	let restored = async {
		let Some(kept) = files.load_kept_keys()? else { return Ok(()) };
		if client.user_id().is_some_and(|user| user.as_str() == kept.user) {
			client.encryption().import_room_keys(files.kept_keys_export(), &kept.passphrase).await?;
		}
		files.forget_kept_keys()?;
		Ok::<(), Box<dyn std::error::Error + Send + Sync>>(())
	};
	if let Err(error) = restored.await {
		events.log(&format!("the keys of the session before could not be restored: {error}"));
	}
}

/// The name the user goes by and their picture, so the app never has to show the Matrix ID
async fn send_profile(client: Client, events: EventSink) {
	let fallback = || client.user_id().map(|id| id.localpart().to_owned()).unwrap_or_default();
	let name = match client.account().get_display_name().await {
		Ok(Some(name)) => name,
		Ok(None) => fallback(),
		Err(error) => {
			events.log(&format!("the display name did not load: {error}"));
			fallback()
		}
	};
	let avatar = client.account().get_avatar_url().await.unwrap_or_else(|error| {
		events.log(&format!("the user's own picture is not known: {error}"));
		None
	});
	events.send(json!({"event": "profile", "name": name, "avatar": media::describe_avatar(avatar.as_deref())}));
}

async fn follow_session_changes(client: Client, events: EventSink, commands: UnboundedSender<Command>) {
	let mut changes = client.subscribe_to_session_changes();
	while let Ok(change) = changes.recv().await {
		if let SessionChange::UnknownToken(_) = change {
			return end_session(&events, &commands);
		}
	}
}

/// Saves new tokens before the refresh returns, since the server turns the old refresh token down from then on, and
/// an app closed before the save would otherwise lose its session. The reload callback only serves OAuth sessions
/// shared between processes, which this engine never makes
fn save_refreshed_tokens(client: &Client, files: SessionFiles, passphrase: String, events: EventSink)
	-> matrix_sdk::Result<()> {
	let reload = Box::new(|client: Client| client.session_tokens().ok_or_else(|| "the client has no session".into()));
	let save = Box::new(move |client: Client| {
		files.save_from_client(&client, &passphrase).map_err(|error| {
			events.notice_failure(gettext("The sign in could not be saved."), &error);
			error.into()
		})
	});
	client.set_session_callbacks(reload, save)
}

impl Worker {
	/// The turn of everything the user sends to a chat, which so arrives in the order they sent it
	const SENDS: &str = "sends";

	async fn run(mut self, mut commands: UnboundedReceiver<Command>) {
		self.restore().await;
		while let Some(command) = commands.recv().await {
			match command {
				Command::CheckServer { server } => self.server_check.replace(sign_in::check_server(server, self.events.clone())),
				Command::SignIn { server, user, password } => {
					self.sign_in(server, sign_in::Way::Password { user, password }).await
				}
				Command::SignInOnWeb { server, create } => self.sign_in(server, sign_in::Way::Web { create }).await,
				Command::CancelSignIn => self.forget_account().await,
				Command::SignedIn { client, passphrase, attempt } => {
					if self.signing_in.finish(attempt) {
						self.finish_sign_in(client, passphrase).await;
					} else {
						self.end_stale_sign_in(client);
					}
				}
				Command::SignOut => self.sign_out().await,
				Command::Forget => self.end_lost_session().await,
				Command::OpenRoom { room, thread, open } => self.open_room(room, thread, open).await,
				Command::SaveDraft { room, thread, text, target, is_edit, slot } => {
					self.save_draft(room, thread, slot, text, target, is_edit).await
				}
				// Waits for the store as a saved draft does
				Command::LeaveWindow { room, thread } => {
					if let Some(room) = self.find_room(&room) {
						drafts::leave_window(room, EventId::parse(&thread).ok(), self.events.clone()).await;
					}
				}
				Command::LoadTarget { event_id, open } => self.act_on_chat("missing messages", |timeline, events| {
					drafts::load_missing(timeline, drafts::MissingTarget { event_id, open }, events)
				}),
				Command::OpenPreview { room, open } => self.open_preview(room, open).await,
				Command::LoadOlder => self.request_rows(shown_rows::Request::Older),
				Command::LoadNewer => self.request_rows(shown_rows::Request::Newer),
				Command::ShowPart { event_id, open } => self.show_part(event_id, open).await,
				Command::FindDay { time, open } => self.find_day(time, open),
				Command::StopPart => self.part_search.abort(),
				// The chat closes before its rows are free to show, so they never show for a moment
				Command::ShowApart { timeline, open, attempt, hold } => {
					if self.part_search.finish(attempt) {
						self.replace_part(timeline, timeline::Place::Apart, open);
					}
					drop(hold);
				}
				Command::ToggleRun { id } => self.request_rows(shown_rows::Request::ToggleRun(id)),
				Command::ShowChanges { kinds } => {
					self.shown.send_modify(|shown| shown.changes = kinds.into_iter().collect());
				}
				Command::ShowReaders { are_named } => self.shown.send_modify(|shown| shown.names_readers = are_named),
				Command::PreviewLinks { in_open, in_encrypted, shows_gifs, shows_maps } => self.shown.send_modify(|shown| {
					shown.links = links::LinkPreviews { in_open, in_encrypted, shows_gifs, shows_maps, ..shown.links };
				}),
				Command::LoadLink { url } => {
					if let Some(client) = self.client() {
						self.spawn_action(links::load(client, url, self.shown.clone(), self.events.clone()));
					}
				}
				Command::SendText { room, thread, text, reply_to } => self.send_text(room, &thread, text, reply_to),
				Command::PreviewMessage { room, text } => {
					self.act_on_room(&room, "preview", |room, events| timeline::preview_message(room, text, events))
				}
				Command::SendSticker { code, reply_to } => self.send(timeline::Outgoing::Sticker { code, reply_to }),
				Command::LoadDictionary { language, address, folder } => {
					tokio::spawn(dictionaries::load(language, address, folder, self.events.clone()));
				}
				Command::FindGifs { text, page } => self.gif_search.replace(gifs::find(text, page, self.events.clone())),
				Command::SendGif { code, text, reply_to } => self.send_gif(&code, text, reply_to),
				Command::AddStickerFile { path } => {
					self.act_on_account(|client, events| stickers::add_file(client, path, events))
				}
				Command::AddSentSticker { event_id } => {
					self.act_on_chat("stickers", |open, events| stickers::add_sent(open, event_id, events))
				}
				Command::RemoveSticker { code } => {
					self.act_on_account(|client, events| stickers::remove(client, code, events))
				}
				Command::AddSentEmoji { event_id, picture } => {
					self.act_on_chat("stickers", |open, events| stickers::add_sent_emoji(open, event_id, picture, events))
				}
				Command::RemoveEmoji { text, open } => self.act_on_chat("stickers", |chat, events| async move {
					stickers::remove_emoji(chat.room().clone(), text, open, events).await
				}),
				Command::SetPackEverywhere { room, key, is_everywhere, open } => self.act_on_chat("packs", |chat, events| async move {
					packs::choose_everywhere(chat.room().clone(), (room, key), is_everywhere, open, events).await
				}),
				Command::Edit { room, thread, event_id, text } => {
					let thread = EventId::parse(&thread).ok();
					self.act_on_room(&room, &format!("{event_id} {}", Self::SENDS),
						|room, events| timeline::edit(room, thread, event_id, text, events))
				}
				Command::Redact { room, event_ids, reason } => self.act_on_room(&room, "deleted messages", |room, events| {
					timeline::redact(room, event_ids, reason, events)
				}),
				Command::FilterRooms { text, is_searching } => self.filter_rooms(text, is_searching),
				Command::ShowSpace { space } => self.show_list(PickedList::named(&space)),
				Command::MoveSpace { space, order } => self.move_space(space, order),
				Command::PreviewSpace { space } => self.preview_space(space),
				Command::RevealRoom { room } => self.reveal_room(room),
				Command::JoinRoom { room, via } => self.join_room(room, via),
				Command::AskToJoin { room, via } => {
					self.act_on_account(|client, events| access::ask_to_join(client, room, parse_servers(&via), events))
				}
				Command::FindSpaceChats { space, text } => {
					if let (Some(client), Some(space)) = (self.client(), self.find_room(&space)) {
						self.space_chats.replace(spaces::find_space_chats(client, space, text, self.events.clone()));
					}
				}
				Command::SetInSpace { space, room, is_inside, text } => self.act_on_room(&space, &room.clone(), |space, events| {
					spaces::set_in_space(space.client(), space, room, is_inside, text, events)
				}),
				Command::SetEntry { room, entry } => {
					self.act_on_room(&room, "entry", |room, events| access::set_entry(room, entry, events))
				}
				Command::SetHistory { room, history } => {
					self.act_on_room(&room, "history", |room, events| access::set_history(room, history, events))
				}
				Command::SetAddress { room, name } => {
					self.act_on_room(&room, "address", |room, events| access::set_address(room, name, events))
				}
				Command::SetListed { room, is_listed } => {
					self.act_on_room(&room, "listing", |room, events| access::set_listed(room, is_listed, events))
				}
				Command::SetRight { room, right, role } => {
					self.act_on_room(&room, "power levels", |room, events| access::set_right(room, right, role, events))
				}
				Command::Encrypt { room } => self.act_on_room(&room, "encryption", access::encrypt),
				Command::Upgrade { room } => self.act_on_room(&room, "upgrade", upgrade::upgrade),
				Command::LeaveRoom { room } => self.leave_room(room, rooms::leave),
				Command::ReportInvite { room, reason } => {
					self.leave_room(room, |room, events| people::report_invite(room, reason, events))
				}
				Command::SearchDirectory { text, is_everywhere } => self.search_directory(text, is_everywhere),
				Command::StartChat { person } => self.start_chat(person),
				Command::OpenSavedMessages => self.act_on_account(saved::open),
				Command::OpenLink { link } => {
					self.act_on_account(|client, events| directory::open_link(client, link, events));
				}
				Command::CreateRoom { name, is_space, space } => self.create_room(name, is_space, space),
				Command::CreatePoll(poll) => {
					let room = poll.room.clone();
					self.act_on_room(&room, Self::SENDS, |room, events| polls::create(room, poll, events));
				}
				Command::SendPlace(place) => {
					let room = place.room.clone();
					self.act_on_room(&room, Self::SENDS, |room, events| places::send(room, place, events));
				}
				Command::Vote { event_id, answer } => {
					self.act_on_chat(&event_id.clone(), |open, events| polls::vote(open, event_id, answer, events))
				}
				Command::StopSharing { room } => self.act_on_room(&room, "live location", places::stop_sharing),
				Command::EndPoll { event_id } => self.act_on_chat(&event_id.clone(), |open, events| polls::end(open, event_id, events)),
				Command::SetPinned { event_id, is_pinned } => {
					self.change_message(timeline::MessageChange::SetPinned(is_pinned), event_id)
				}
				Command::Forward { event_ids, room } => {
					// No room stands for Saved Messages before that chat exists
					let target = self.find_room(&room);
					if target.is_some() || room.is_empty() {
						self.forward(event_ids, target);
					}
				}
				Command::Answer { room, thread, event_id, text, is_private } => {
					if let (Some(room), Ok(id)) = (self.find_room(&room), EventId::parse(&event_id)) {
						let turn = Self::name_sends(Some(&room));
						let thread = EventId::parse(&thread).ok();
						self.spawn_in_turn(turn, timeline::answer(room, thread, id, text, is_private, self.events.clone()));
					}
				}
				Command::ResolveUnsent { room, transaction, is_retry } => self.resolve_unsent(&room, transaction, is_retry),
				Command::FindTargets { text } => self.find_targets(text).await,
				Command::Share { id, name, room } => {
					let target = self.find_room(&room);
					if target.is_some() || room.is_empty() {
						if let Some(client) = self.client() {
							let turn = Self::name_sends(target.as_ref());
							self.spawn_in_turn(turn, share::share(client, id, name, target, self.events.clone()));
						}
					}
				}
				Command::CopyLink { id, via, event_id } => {
					self.act_on_account(|client, events| share::copy_link(client, id, parse_servers(&via), event_id, events))
				}
				Command::LetInByLink { room } => self.act_on_room(&room, "entry", access::let_in_by_link),
				Command::FindMessages { room, text } => {
					if let Some(room) = self.find_room(&room) {
						self.message_search.replace(search::find_messages(room, text, self.events.clone()));
					}
				}
				Command::SetFavourite { room, is_favourite } => {
					self.act_on_room(&room, "favourite", |room, events| rooms::set_favourite(room, is_favourite, events))
				}
				Command::SetLowPriority { room, is_low_priority } => {
					self.act_on_room(&room, "low priority",
						|room, events| rooms::set_low_priority(room, is_low_priority, events))
				}
				Command::MarkUnread { room } => {
					self.act_on_room(&room, "unread mark", |room, events| rooms::set_marked_unread(room, true, events))
				}
				Command::FollowPerson { room, person } => {
					if let Some(active) = &self.active {
						let (client, filter) = (active.client.clone(), active.room_filter.subscribe());
						let room = self.find_room(&room);
						self.person.replace(people::follow_person(client, room, person, filter, self.events.clone()));
					}
				}
				Command::ForgetPerson => self.person.abort(),
				Command::ChangePerson { room, person, change, reason } => {
					if let Some(client) = self.client() {
						let room = self.find_room(&room);
						let turn = change.name_turn(&person);
						self.spawn_in_turn(turn, people::change_person(client, room, person, change, reason, self.events.clone()));
					}
				}
				Command::SetRole { room, person, role } => {
					self.act_on_room(&room, "power levels", |room, events| people::set_role(room, person, role, events))
				}
				Command::ReportPerson { person, reason } => {
					self.act_on_account(|client, events| people::report_person(client, person, reason, events))
				}
				Command::ReportRoom { room, reason } => {
					self.act_on_room(&room, "reports", |room, events| people::report_room(room, reason, events))
				}
				Command::ReportMessage { room, event_id, reason } => {
					self.act_on_room(&room, "reports", |room, events| people::report_message(room, event_id, reason, events))
				}
				Command::SetRoomName { room, name } => {
					self.act_on_room(&room, "name", |room, events| identity::set_room_name(room, name, events))
				}
				Command::SetRoomTopic { room, topic } => {
					self.act_on_room(&room, "topic", |room, events| identity::set_room_topic(room, topic, events))
				}
				Command::SetRoomPicture { room, path } => {
					self.act_on_room(&room, "picture", |room, events| identity::set_room_picture(room, path, events))
				}
				Command::SetOwnName { name } => {
					self.act_on_account(|client, events| identity::set_own_name(client, name, events))
				}
				Command::SetOwnPicture { path } => {
					self.act_on_account(|client, events| identity::set_own_picture(client, path, events))
				}
				Command::FollowDevices => {
					if let Some(client) = self.client() {
						let account = account::follow_account(client.clone(), self.events.clone());
						let devices = devices::follow_devices(client, self.events.clone());
						self.devices.replace(async {
							tokio::join!(account, devices);
						});
					}
				}
				Command::ForgetDevices => self.devices.abort(),
				Command::SignOutDevice { device, password } => {
					if let Some(client) = self.client() {
						let sign_out = devices::sign_out_device(client, device.clone(), password, self.events.clone());
						self.device_sign_outs.entry(device).or_default().replace(sign_out);
					}
				}
				Command::OpenAccountPage => self.act_on_account(account::open_page),
				Command::ChangePassword { old, new } => {
					self.act_on_account(|client, events| account::change_password(client, old, new, events))
				}
				Command::SetTakesInvites { takes_invites } => {
					self.act_on_account(|client, events| account::set_takes_invites(client, takes_invites, events))
				}
				Command::SetPicturePreviews { previews } => {
					let choice = PictureConfig { previews: Some(previews), ..Default::default() };
					self.act_on_account(|client, events| hiding::change_account(client, choice, events))
				}
				Command::SetPresence { presence } => {
					self.presence = Some(presence);
					if let Some(client) = self.client() {
						self.share_presence(client);
					}
				}
				Command::ChooseVoice(choices) => self.media.desk.choose(choices),
				Command::JoinCall { room, call, is_muted, volumes } => if let Some(room) = self.find_room(&room) {
					// It would take the user out of this one too
					self.forgotten_calls.end().await;
					let (before, media, events) = (self.call.take(), self.media.clone(), self.events.clone());
					self.call = Some(VoiceChat::join(room, call, before, media, is_muted, volumes, events));
				} else {
					let message = gettext("Could not join the voice chat.");
					self.events.send(json!({"event": "call-state", "call": call, "state": "failed", "message": message}));
				}
				Command::DeclineCall { room, ring } => if let Some(room) = self.find_room(&room) {
					tokio::spawn(voice::ringing::decline(room, ring, self.events.clone()));
				}
				Command::LeaveCall => if let Some(call) = &self.call {
					call.start_leaving();
				}
				Command::SetMuted { is_muted } => if let Some(call) = &self.call {
					call.set_muted(is_muted);
				}
				Command::Show { scene, is_on } => if let Some(call) = &self.call {
					call.show(scene, is_on);
				}
				Command::SetViews { views } => {
					self.media.gallery.set_views(views.clone());
					if let Some(call) = &self.call {
						call.set_views(views);
					}
				}
				Command::SetPersonVolume { user, volume } => if let Some(call) = &self.call {
					call.set_volume(user, volume);
				}
				Command::SetInvitePictures { are_shown } => {
					let choice = PictureConfig { invite_avatars: Some(are_shown), ..Default::default() };
					self.act_on_account(|client, events| hiding::change_account(client, choice, events))
				}
				Command::ChoosePicture { event_id, is_shown } => {
					self.act_on_account(|client, events| hiding::choose_message(client, event_id, is_shown, events))
				}
				Command::StartVerification { device } => {
					if let Some(verifier) = self.active.as_ref().map(|active| active.verifier.clone()) {
						self.act_on_account(|client, _| devices::compare_with_device(client, verifier, device));
					}
				}
				Command::ConfirmPerson { person, name } => {
					if let Some(verifier) = self.active.as_ref().map(|active| active.verifier.clone()) {
						self.act_on_account(|client, _| devices::compare_with_person(client, verifier, person, name));
					}
				}
				Command::FollowChat(room) => self.follow_chat(&room).await,
				Command::AnswerVerification { is_yes } => {
					if let Some(active) = &self.active {
						active.verifier.answer(is_yes);
					}
				}
				Command::FindReaders { event_id, most } => self.find_readers(event_id, most),
				Command::FindMentionable { room, text } => self.find_mentionable(&room, text),
				Command::LoadMembers { list, room } => self.load_members(list, room),
				Command::FindMembers { list, text } => {
					if let Some(list) = self.member_lists.get(&list) {
						list.query.send_replace(members::MemberQuery::new(text));
					}
				}
				Command::MoreMembers { list } => {
					if let Some(list) = self.member_lists.get(&list) {
						list.query.send_modify(members::MemberQuery::show_more);
					}
				}
				Command::WatchMembers { list, people } => {
					if let Some(watch) = self.member_lists.get(&list).and_then(|list| list.watch.as_ref()) {
						watch.follow(people);
					}
				}
				Command::ForgetMembers { list } => {
					if let Some(mut list) = self.member_lists.remove(&list) {
						list.task.abort();
					}
				}
				Command::FollowAccess { room } => {
					if let Some(room) = self.find_room(&room) {
						self.follow_info_rooms(&room);
						self.access.replace(access::follow_access(room, self.events.clone()));
					}
				}
				Command::ForgetInfo => {
					self.access.abort();
					self.info_rooms.abort();
					self.browsing.abort();
				}
				Command::Browse { room, collection, open } => self.browse(room, collection, open),
				Command::BrowseEdits { room, event_id, open } => self.browse_edits(room, event_id, open),
				Command::BrowseMore => self.browse_more.notify_one(),
				Command::ForgetBrowsed => self.browsing.abort(),
				Command::FindInvitees { room, text } => self.find_invitees(room, text),
				Command::Invite { room, person } => self.invite(room, person),
				Command::SetRoomMode { room, mode } => self.change_rule(RuleChange::Room { room, mode }),
				Command::SetKindNotifies { is_direct, notifies } => self.change_rule(RuleChange::Kind { is_direct, notifies }),
				Command::SetOccasionNotifies { occasion, notifies } => {
					self.change_rule(RuleChange::Occasion { occasion, notifies })
				}
				Command::SetKeyword { word, is_added } => self.change_rule(RuleChange::Keyword { word, is_added }),
				Command::ToggleReaction { event_id, key } => {
					self.change_message(timeline::MessageChange::ToggleReaction(key), event_id)
				}
				Command::ListReactors { event_id } => {
					if let Some(open) = &self.open {
						let task = timeline::list_reactors(open.timeline.clone(), event_id, self.events.clone());
						self.reactor_search.replace(task);
					}
				}
				Command::MarkRead { is_private } => self.mark_read(is_private).await,
				Command::MoveNewLine => {
					if let Some(open) = &self.open && let Some(seen) = open.seen.clone() {
						self.spawn_action(timeline::move_new_line(open.timeline.clone(), seen, self.events.clone()));
					}
				}
				Command::MarkRoomRead { room, is_private } => {
					if let Some(room) = self.find_room(&room) {
						self.spawn_action(timeline::mark_room_read(room, is_private, self.events.clone()));
					}
				}
				Command::Typing { room, is_typing } => {
					self.act_on_room(&room, "typing", |room, events| timeline::send_typing_notice(room, is_typing, events))
				}
				Command::LoadMedia { request } => self.load_media(request),
				Command::SaveMedia { request, path } => self.save_media(request, media::Target::File(path.into())),
				Command::DownloadMedia { request, folder, name } => {
					self.save_media(request, media::Target::Folder(folder, name));
				}
				Command::SendFiles(files) => self.send_files(files),
				Command::GiveFile { number, file } => {
					if let Some(reading) = self.reading.get(&number) {
						// Nobody waits for one that left already
						let _ = reading.send(file);
					}
				}
				Command::Recover { key } => {
					self.act_on_recovery(|client, setup, events| recovery::recover(client, key, setup, events))
				}
				Command::ShowRecoveryKey => self.act_on_recovery(recovery::send_key),
				Command::MakeRecoveryKey => self.act_on_recovery(recovery::make_key),
				Command::StartOver { password } => self.start_over(password),
				Command::CallOffStartOver => self.call_off_start_over(),
				Command::Stop(done) => {
					self.stop().await;
					// The engine waits for this answer, so it is always heard
					let _ = done.send(());
					return;
				}
			}
		}
	}

	fn share_presence(&mut self, client: Client) {
		if let Some(presence) = self.presence.clone() {
			self.presence_change.replace(statuses::share_presence(client, presence, self.events.clone()));
		}
	}

	async fn start_syncing(&mut self, client: Client, passphrase: String) -> Result<(), String> {
		save_refreshed_tokens(&client, self.files.clone(), passphrase, self.events.clone())
			.map_err(|error| self.events.plain(gettext("The sign in could not be saved.\nSign in again."), error))?;
		client.send_queue().enable_upload_progress(true);
		// The library says online by itself, also before the app tells what others may see
		client.set_presence(PresenceState::Offline, None, false).await
			.map_err(|error| self.events.plain(gettext("The chats could not be loaded.\nRestart the app."), error))?;
		self.share_presence(client.clone());
		let sync = SyncService::builder(client.clone())
			.with_offline_mode()
			.build()
			.await
			.map_err(|error| self.events.plain(gettext("The chats could not be loaded.\nRestart the app."), error))?;
		let sync = Arc::new(sync);
		let service = sync.room_list_service();
		let events = self.events.clone();
		let (room_filter, filter) = watch::channel(rooms::RoomFilter::default());
		let moved_spaces = watch::Sender::new(spaces::MovedSpaces::default());
		let rules = client.notification_settings().await;
		let recovery_setup = recovery::Setup::default();
		let notified = notifications::Notified::default();
		let joined = sending::start(&client).await
			.map_err(|error| self.events.plain(gettext("The chats could not be loaded.\nRestart the app."), error))?;
		hiding::load(&client, &self.events).await
			.map_err(|error| self.events.plain(gettext("The chats could not be loaded.\nRestart the app."), error))?;
		let (statuses, status_work) = statuses::follow_statuses(client.clone(), self.events.clone());
		let tasks = vec![
			tokio::spawn(status_work),
			tokio::spawn(follow_sync_state(sync.clone(), client.clone(), statuses.clone(), self.events.clone(), self.commands.clone())),
			tokio::spawn(send_profile(client.clone(), self.events.clone())),
			tokio::spawn(confirmation::describe(client.clone(), self.events.clone())),
			tokio::spawn(sending::follow_sending(client.clone(), sync.clone(), joined, self.events.clone())),
			tokio::spawn(media::find_upload_limit(client.clone(), self.events.clone())),
			tokio::spawn(links::check_server(client.clone(), self.shown.clone(), self.events.clone())),
			tokio::spawn(async move {
				if let Err(error) = rooms::follow_room_list(&service, filter, &events).await {
					events.notice_failure(gettext("The chat list stopped updating.\nRestart the app."), error);
				}
			}),
			tokio::spawn(reads::follow_rows(client.clone(), self.events.clone())),
			tokio::spawn(follow_session_changes(client.clone(), self.events.clone(), self.commands.clone())),
			tokio::spawn(recovery::follow_recovery(client.clone(), self.events.clone(), recovery_setup.clone())),
			tokio::spawn(recovery::find_backup(client.clone(), self.events.clone())),
			tokio::spawn(recovery::follow_devices_and_recovery(client.clone(), self.events.clone())),
			tokio::spawn(spaces::follow_spaces(client.clone(), room_filter.clone(), moved_spaces.clone(), self.events.clone())),
			tokio::spawn(emoji::follow_recent(client.clone(), self.events.clone())),
			tokio::spawn(stickers::follow_stickers(client.clone(), self.events.clone())),
			tokio::spawn(people::follow_blocked(client.clone(), self.events.clone())),
			tokio::spawn(suspension::follow_suspension(client.clone(), self.events.clone())),
			tokio::spawn(hiding::follow_account(client.clone(), self.events.clone())),
			tokio::spawn(notification_rules::follow_rules(client.clone(), rules.clone(), self.shown.clone(), self.events.clone())),
			tokio::spawn(badges::follow_badges(client.clone(), rules.clone(), room_filter.subscribe(), self.events.clone())),
			tokio::spawn(notifications::mark_start(client.clone(), sync.room_list_service(), notified.clone())),
			tokio::spawn(membership::follow_membership(client.clone(), self.events.clone())),
			tokio::spawn(upgrade::follow_upgrades(client.clone(), self.events.clone())),
			tokio::spawn(voice::presence::tell_offer(client.clone(), self.events.clone())),
		];
		self.forgotten_calls.replace(voice::presence::leave_forgotten(client.clone(), self.events.clone()));
		notifications::follow_notifications(&client, notified, self.events.clone()).await;
		voice::ringing::follow_rings(&client, self.events.clone());
		typing::follow_typing(&client, self.events.clone());
		deletions::follow_deletions(&client);
		saved::follow_account(&client);
		let verifier = devices::Verifier::new(self.events.clone(), self.commands.clone());
		devices::hear_requests(&client, verifier.clone());
		rooms::subscribe(&client, &sync.room_list_service(), &[]).await;
		sync.start().await;
		self.active = Some(Active {
			client,
			sync,
			room_filter,
			moved_spaces,
			known_rooms: Default::default(),
			tasks,
			recent: Default::default(),
			rules,
			verifier,
			statuses,
			recovery_setup,
			start_over: None,
		});
		Ok(())
	}

	/// Opens the saved account from its store alone, so the app starts with its chats even without a network
	async fn restore(&mut self) {
		let saved = match self.files.load() {
			Ok(Some(saved)) => saved,
			Ok(None) => return send_state(&self.events, "signed-out", None),
			Err(error) => {
				let message = self.events.plain(gettext("The saved sign in could not be read.\nSign in again."), error);
				self.events.send(json!({"event": "signed-out", "message": message}));
				return send_state(&self.events, "signed-out", None);
			}
		};
		send_state(&self.events, "restoring", None);
		let built = match client_builder(&self.files.store_folder(), &saved.store_passphrase).await {
			Ok(builder) => builder.homeserver_url(&saved.homeserver).build().await,
			Err(error) => Err(error),
		};
		let client = match built {
			Ok(client) => client,
			Err(error) => {
				let message = self.events.plain(gettext("The saved account could not be opened.\nRestart the app."), error);
				return self.events.send(json!({"event": "error", "message": message}));
			}
		};
		let session = match saved.tokens {
			SavedTokens::Matrix(session) => AuthSession::Matrix(session),
			SavedTokens::OAuth(session) => AuthSession::OAuth(Box::new(session)),
		};
		if let Err(error) = client.restore_session(session).await {
			let message = self.events.plain(gettext("The saved account could not be opened.\nRestart the app."), error);
			return self.events.send(json!({"event": "error", "message": message}));
		}
		if let Err(message) = self.start_syncing(client, saved.store_passphrase).await {
			self.events.send(json!({"event": "error", "message": message}));
		}
	}

	/// Ends the account signed in before, and signs in in a task of its own, so the user can still cancel or quit
	async fn sign_in(&mut self, server: String, way: sign_in::Way) {
		send_state(&self.events, "signing-in", None);
		// The account signed in before still syncs into the files about to be deleted
		self.stop().await;
		if let Err(error) = self.files.forget() {
			let message = self.events.plain(gettext("The old account could not be cleared.\nRestart the app."), error);
			return send_sign_in_failure(&self.events, &message);
		}
		let (store, passphrase) = (self.files.store_folder(), SessionFiles::new_passphrase());
		let (events, commands) = (self.events.clone(), self.commands.clone());
		let attempt = self.signing_in.next_number();
		self.signing_in.replace(async move {
			match sign_in::sign_in(&store, &passphrase, &server, way, &events).await {
				// The worker only ends when the engine is freed, which ends this task first
				Ok(client) => drop(commands.send(Command::SignedIn { client, passphrase, attempt })),
				Err(message) => send_sign_in_failure(&events, &message),
			}
		});
	}

	/// A sign in the user gave up on still made a device on the server, which goes again
	fn end_stale_sign_in(&self, client: Client) {
		let events = self.events.clone();
		// Not an action of the account, since the next account stops those
		tokio::spawn(async move {
			if let Err(error) = client.logout().await {
				events.log(&format!("a cancelled sign in could not be ended on the server: {error}"));
			}
		});
	}

	async fn finish_sign_in(&mut self, client: Client, passphrase: String) {
		if let Err(error) = self.files.save_from_client(&client, &passphrase) {
			return send_sign_in_failure(&self.events, &self.events.plain(gettext("The sign in could not be saved.\nTry again."), error));
		}
		match self.start_syncing(client.clone(), passphrase).await {
			Ok(()) => self.spawn_action(restore_kept_keys(client, self.files.clone(), self.events.clone())),
			Err(message) => send_sign_in_failure(&self.events, &message),
		}
	}

	/// Closes the open chat, and gives back what keeps the user's place in it and the texts still on their way
	fn leave_chat(&mut self) -> Option<impl Future<Output = ()> + Send + use<>> {
		self.part_search.abort();
		self.preview.abort();
		self.preview_requests = None;
		self.open.take().map(|open| open.leave(self.events.clone()))
	}

	async fn follow_chat(&self, room: &RoomId) {
		let Some(active) = &self.active else { return };
		let open = self.open.as_ref().map(|open| open.timeline.room().room_id());
		let followed: Vec<&RoomId> = open.into_iter().chain([room]).collect();

		rooms::subscribe(&active.client, &active.sync.room_list_service(), &followed).await;
	}

	/// Opens the chat beside the list, closing the one open before, or none for an empty ID
	async fn open_room(&mut self, room_id: String, thread: String, open: i64) {
		if let Some(task) = self.leave_chat() {
			self.spawn_action(task);
		}
		let Some(active) = self.active.as_mut() else { return };
		let service = active.sync.room_list_service();
		let Ok(id) = RoomId::parse(&room_id) else {
			return rooms::subscribe(&active.client, &service, &[]).await;
		};
		rooms::subscribe(&active.client, &service, &[&id]).await;
		let Some(room) = active.client.get_room(&id) else {
			return self.events.notice(gettext("This chat is not available."));
		};
		let thread = match thread.as_str() {
			"" => None,
			thread => match EventId::parse(thread) {
				Ok(thread) => Some(thread),
				Err(error) => {
					self.events.log(&format!("a thread was named by a wrong ID {thread}: {error}"));
					return self.events.notice(gettext("This thread is not available."));
				}
			},
		};
		if room.is_marked_unread() {
			self.actions.spawn(rooms::set_marked_unread(room.clone(), false, self.events.clone()));
		}
		match timeline::open_timeline(&mut active.recent, room, thread.clone(), open,
			self.shown.subscribe(), active.statuses.clone(), self.events.clone()).await {
			Ok((timeline, read)) => {
				for missing in drafts::load_drafts(&timeline.timeline, thread.as_deref(), open, &self.events).await {
					self.spawn_action(drafts::load_missing(timeline.timeline.clone(), missing, self.events.clone()));
				}
				if !read.is_empty() {
					self.open_new(&timeline, read, open);
				}
				self.open = Some(timeline);
			}
			Err(message) => self.events.notice(message),
		}
	}

	/// Opens the chat at the line above the new messages, once that is where the user stopped reading, or else at its end
	fn open_new(&mut self, chat: &timeline::OpenTimeline, read: Vec<OwnedEventId>, open: i64) {
		const LONGEST_WAIT: Duration = Duration::from_secs(10);
		let timeline = chat.timeline.clone();
		let mut hold = RowsHold { requests: chat.requests.clone(), has_line: false };
		let (events, commands) = (self.events.clone(), self.commands.clone());
		let attempt = self.part_search.next_number();
		self.part_search.replace(async move {
			let found = tokio::time::timeout(LONGEST_WAIT, timeline::find_new(&timeline, read)).await
				.map_err(Into::into)
				.flatten();
			match found {
				Ok(Some(timeline)) => {
					drop(commands.send(Command::ShowApart { timeline, open, attempt, hold: Some(hold) }));
				}
				Ok(None) => hold.open_at_line(&timeline).await,
				Err(error) => events.log(&format!("the new messages did not load: {error}")),
			}
		});
	}

	async fn open_preview(&mut self, room: String, open: i64) {
		self.open_room(String::new(), String::new(), open).await;
		let (Some(client), Ok(room)) = (self.client(), RoomId::parse(&room)) else { return };
		let (requests, asked) = unbounded_channel();
		self.preview_requests = Some(requests);
		self.preview.replace(preview::preview_chat(client, room, open, asked, self.events.clone()));
	}

	async fn show_part(&mut self, event_id: String, open: i64) {
		let Some(chat) = &self.open else { return };
		if event_id.is_empty() {
			let room = chat.timeline.room().clone();
			let Some(active) = self.active.as_mut() else { return };
			return match active.recent.take(&room).await {
				Ok(timeline) => self.replace_part(timeline, timeline::Place::End, open),
				Err(error) => {
					self.events.notice_failure(gettext("The newest messages could not be shown.\nTry again."), error);
				}
			};
		}
		let Ok(target) = EventId::parse(&event_id) else {
			return timeline::send_part(&self.events, open, timeline::Place::Missing);
		};
		let (timeline, thread, requests) = (chat.timeline.clone(), chat.thread.clone(), chat.requests.clone());
		let (events, commands) = (self.events.clone(), self.commands.clone());
		let attempt = self.part_search.next_number();
		self.part_search.replace(async move {
			match timeline::find_message(timeline, thread, target.clone(), &events).await {
				timeline::Found::Loaded => {
					// The chat may close meanwhile, and then nobody waits for the message
					drop(requests.send(shown_rows::Request::Around { event_id: target, part: open }));
				}
				timeline::Found::Apart(timeline) => {
					drop(commands.send(Command::ShowApart { timeline, open, attempt, hold: None }));
				}
				timeline::Found::Nowhere => timeline::send_part(&events, open, timeline::Place::Missing),
			}
		});
	}

	fn find_day(&mut self, time: i64, open: i64) {
		// The library asks a server that answers with errors again and again
		const LONGEST_WAIT: Duration = Duration::from_secs(30);
		let mut answer = json!({"event": "day-found", "open": open});
		let Some(chat) = &self.open else { return self.events.send(answer) };
		let (room, events) = (chat.timeline.room().clone(), self.events.clone());
		let time = MilliSecondsSinceUnixEpoch(UInt::new_saturating(time.max(0).unsigned_abs()));

		self.part_search.replace(async move {
			let found = tokio::time::timeout(LONGEST_WAIT, days::find_message_from(&room, time)).await
				.map_err(|late| late.to_string())
				.and_then(|found| found.map_err(|error| error.to_string()));
			match found {
				Ok(message) => answer["event-id"] = json!(message.map(|id| id.to_string()).unwrap_or_default()),
				Err(error) => {
					events.notice(events.explain(gettext("That day could not be opened."), error));
				}
			}
			events.send(answer);
		});
	}

	/// Shows another part of the open chat in place of the one that shows
	fn replace_part(&mut self, timeline: Arc<matrix_sdk_ui::Timeline>, place: timeline::Place, open: i64) {
		if let Some(task) = self.leave_chat() {
			self.spawn_action(task);
		}
		let newest = self.active.as_ref().and_then(|active| active.recent.find(timeline.room())).cloned();
		let opening = match place {
			timeline::Place::Apart => shown_rows::Opening::Whole(newest),
			_ => shown_rows::Opening::Newest,
		};
		timeline::send_part(&self.events, open, place);
		self.open = self.active.as_ref().map(|active| timeline::follow_timeline(timeline, None, opening, open,
			self.shown.subscribe(), active.statuses.clone(), self.events.clone()));
	}

	/// Waits for the store, which is quick, so a draft saved on leaving a chat is there when the chat opens again
	async fn save_draft(&self, room: String, thread: String, slot: Slot, text: String, target: String, is_edit: bool) {
		let Some(active) = &self.active else { return };
		let Some(room) = RoomId::parse(&room).ok().and_then(|id| active.client.get_room(&id)) else { return };
		let is_open = self.open.as_ref().is_some_and(|open| open.timeline.room().room_id() == room.room_id());
		let thread = EventId::parse(&thread).ok();
		drafts::save_draft(&room, thread, slot, text, target, is_edit, self.events.clone()).await;
		// The list shows no draft of the open chat, which changes with each pause in writing
		if !is_open {
			rooms::list_anew(&room).await;
		}
	}

	fn request_rows(&self, request: shown_rows::Request) {
		if let Some(open) = &self.open {
			open.request_rows(request);
		} else if let Some(preview) = &self.preview_requests {
			let _ = preview.send(request);
		}
	}

	fn send(&mut self, outgoing: timeline::Outgoing) {
		let thread = self.open.as_ref().and_then(|open| open.thread.clone());
		self.act_on_chat(Self::SENDS, |chat, events| timeline::send(chat, thread, outgoing, events));
	}

	/// Sends to the open chat or thread, or to another one, whose message has a window of its own
	fn send_text(&mut self, room: String, thread: &str, text: String, reply_to: String) {
		let thread = EventId::parse(thread).ok();
		let is_open = |open: &timeline::OpenTimeline| open.timeline.room().room_id().as_str() == room && open.thread == thread;

		if self.open.as_ref().is_some_and(is_open) {
			return self.send(timeline::Outgoing::Text { text, reply_to });
		}
		self.act_on_room(&room, Self::SENDS, |room, events| async move {
			timeline::send_elsewhere(&room, thread, EventId::parse(reply_to).ok(), &text, &events).await;
		});
	}

	fn act_on_chat<F: Future<Output = ()> + Send + 'static>(&mut self, thing: &str,
		act: impl FnOnce(Arc<matrix_sdk_ui::Timeline>, EventSink) -> F) {
		if let Some(open) = &self.open {
			let thing = format!("{} {thing}", open.timeline.room().room_id());
			self.spawn_in_turn(thing, act(open.timeline.clone(), self.events.clone()));
		}
	}

	/// The pins of a chat are one list, so a change of one waits for that of any other
	fn change_message(&mut self, change: timeline::MessageChange, event_id: String) {
		const PINS: &str = "pinned messages";
		let is_pin = matches!(change, timeline::MessageChange::SetPinned(_));
		let thing = if is_pin { PINS.to_owned() } else { event_id.clone() };
		self.act_on_chat(&thing, |open, events| timeline::change_message(open, event_id, change, events));
	}

	/// The turn of what goes to the chat, or to Saved Messages
	fn name_sends(target: Option<&matrix_sdk::Room>) -> String {
		format!("{} {}", target.map_or("", |room| room.room_id().as_str()), Self::SENDS)
	}

	fn forward(&mut self, event_ids: Vec<String>, target: Option<matrix_sdk::Room>) {
		if let Some(open) = &self.open {
			let task = forwards::forward(open.timeline.clone(), event_ids, target.clone(), self.events.clone());
			self.spawn_in_turn(Self::name_sends(target.as_ref()), task);
		}
	}

	/// One after another, since the words of a stopped file go to the next one, which the user may stop too
	fn resolve_unsent(&mut self, room: &str, transaction: String, is_retry: bool) {
		const UNSENT: &str = "unsent messages";
		if is_retry {
			self.act_on_chat(UNSENT, |timeline, events| unsent::send_again(timeline, transaction, events));
		} else {
			self.act_on_room(room, UNSENT, |room, events| unsent::cancel(room, transaction, events));
		}
	}

	async fn find_targets(&self, text: String) {
		if let Some(active) = &self.active {
			rooms::find_targets(&active.client, &text, &self.events).await;
		}
	}

	fn find_readers(&mut self, event_id: String, most: usize) {
		if let Some(open) = &self.open {
			// The receipts of a thread are its own
			let newest = self.active.as_ref().filter(|_| open.thread.is_none())
				.and_then(|active| active.recent.find(open.timeline.room())).cloned();
			let task = timeline::find_readers(open.timeline.clone(), newest, event_id, most, self.events.clone());
			self.reader_search.replace(task);
		} else {
			// A preview only shows what was written
			timeline::tell_readers(&self.events, &event_id, Vec::new(), 0);
		}
	}

	fn find_mentionable(&mut self, room: &str, text: String) {
		let (Some(room), Some(active)) = (self.find_room(room), &self.active) else { return };
		let open = self.open.as_ref().map(|open| &open.timeline).filter(|open| open.room().room_id() == room.room_id());
		let timeline = open.or_else(|| active.recent.find(&room)).cloned();
		self.mention_search.replace(members::find_mentionable(room, timeline, text, self.events.clone()));
	}

	/// Runs an action in a task of its own, so a slow server never holds up the commands behind it. The account
	/// stops with its actions, so none outlives it into the next one
	fn spawn_action(&mut self, task: impl Future<Output = ()> + Send + 'static) {
		while self.actions.try_join_next().is_some() {}
		self.actions.spawn(task);
	}

	/// Runs an action after the ones before it on the same thing, so a choice taken back at once also ends taken back
	fn spawn_in_turn(&mut self, thing: String, task: impl Future<Output = ()> + Send + 'static) {
		self.turns.retain(|_, turn| matches!(turn.try_recv(), Err(TryRecvError::Empty)));
		let (done, turn) = oneshot::channel::<()>();
		let before = self.turns.insert(thing, turn);
		self.spawn_action(async move {
			if let Some(before) = before {
				// It ends by going away
				let _ = before.await;
			}
			task.await;
			drop(done);
		});
	}

	/// Joins in a task of its own, since the server may take a while, and the chat list shows the result
	fn join_room(&mut self, room: String, via: Vec<String>) {
		let Some(active) = &self.active else { return };
		let (client, events) = (active.client.clone(), self.events.clone());
		let Ok(id) = RoomOrAliasId::parse(&room) else {
			return rooms::send_membership_failure(&events, &room, &gettext("This chat is not available."));
		};
		let via = parse_servers(&via);
		self.spawn_action(async move {
			if let Err(error) = client.join_room_by_id_or_alias(&id, &via).await {
				rooms::send_membership_failure(&events, &room, &describe_join_error(&error, &events));
			}
		});
	}

	/// Leaves in a task of its own, since the server may take a while, and the chat list shows the result
	fn leave_room<T: Future<Output = ()> + Send + 'static>(&mut self, room_id: String,
		leave: impl FnOnce(matrix_sdk::Room, EventSink) -> T) {
		match self.find_room(&room_id) {
			Some(room) => self.spawn_action(leave(room, self.events.clone())),
			None => rooms::send_membership_failure(&self.events, &room_id, &gettext("This chat is not available.")),
		}
	}

	fn search_directory(&mut self, text: String, is_everywhere: bool) {
		let Some(active) = &self.active else { return };
		self.directory_search.replace(directory::search(active.client.clone(), text, is_everywhere, self.events.clone()));
	}

	/// In turn, so a second click finds the chat that the first one made
	fn start_chat(&mut self, person: String) {
		let Some(active) = &self.active else { return };
		let task = directory::start_chat(active.client.clone(), person.clone(), self.events.clone());
		self.spawn_in_turn(person, task);
	}

	fn find_room(&self, room: &str) -> Option<matrix_sdk::Room> {
		let active = self.active.as_ref()?;
		RoomId::parse(room).ok().and_then(|id| active.client.get_room(&id))
	}

	fn client(&self) -> Option<Client> {
		self.active.as_ref().map(|active| active.client.clone())
	}

	/// The thing of the chat that the action changes, such as its name, or a message by its ID, sets what it waits for
	fn act_on_room<T: Future<Output = ()> + Send + 'static>(&mut self, room: &str, thing: &str,
		action: impl FnOnce(matrix_sdk::Room, EventSink) -> T) {
		if let Some(room) = self.find_room(room) {
			self.spawn_in_turn(format!("{} {thing}", room.room_id()), action(room, self.events.clone()));
		}
	}

	fn act_on_account<T: Future<Output = ()> + Send + 'static>(&mut self, action: impl FnOnce(Client, EventSink) -> T) {
		if let Some(client) = self.client() {
			self.spawn_action(action(client, self.events.clone()));
		}
	}

	fn load_members(&mut self, number: i64, room: String) {
		let (Some(room), Some(active)) = (self.find_room(&room), &self.active) else { return };
		let list = self.member_lists.entry(number).or_default();
		list.query.send_replace(members::MemberQuery::new(String::new()));
		list.watch = Some(active.statuses.watch());
		list.task.replace(members::follow_members(number, room, list.query.subscribe(), self.events.clone()));
	}

	fn browse(&mut self, room: String, collection: browse::Collection, open: i64) {
		if let Some(room) = self.find_room(&room) {
			self.browse_more = Arc::default();
			self.browsing.replace(browse::browse(room, collection, open, self.browse_more.clone(), self.events.clone()));
		}
	}

	fn browse_edits(&mut self, room: String, event_id: String, open: i64) {
		if let (Some(room), Ok(id)) = (self.find_room(&room), EventId::parse(event_id)) {
			self.browse_more = Arc::default();
			self.browsing.replace(edits::browse_edits(room, id, open, self.browse_more.clone(), self.events.clone()));
		}
	}

	fn find_invitees(&mut self, room: String, text: String) {
		let (Some(active), Some(room)) = (&self.active, self.find_room(&room)) else { return };
		let task = members::find_invitees(active.client.clone(), room, text, self.events.clone());
		self.invitee_search.replace(task);
	}

	fn invite(&mut self, room: String, person: String) {
		if let Some(room) = self.find_room(&room) {
			self.spawn_action(members::invite(room, person, self.events.clone()));
		}
	}

	fn change_rule(&mut self, change: RuleChange) {
		if let Some(active) = &self.active {
			let task = notification_rules::change_rule(active.client.clone(), active.rules.clone(), change, self.events.clone());
			self.spawn_in_turn("notification rules".to_owned(), task);
		}
	}

	fn create_room(&mut self, name: String, is_space: bool, space: String) {
		let Some(active) = &self.active else { return };
		let task = create::create_room(active.client.clone(), name, is_space, space, self.events.clone());
		self.spawn_action(task);
	}

	fn filter_rooms(&self, text: String, is_searching: bool) {
		if let Some(active) = &self.active {
			let named = directory::known_room(&active.client, &text);
			active.room_filter.send_modify(|filter| {
				filter.text = text;
				filter.is_searching = is_searching;
				filter.named = named;
			});
		}
	}

	/// Shows the list that the chat is in, except over a search, which stays as the user left it
	fn reveal_room(&mut self, room: String) {
		let found = self.find_room(&room);
		let Some(active) = &self.active else { return };
		if active.room_filter.borrow().is_searching {
			if let Some(room) = found {
				self.spawn_action(rooms::tell_of_room(room, self.events.clone()));
			}
			return;
		}
		let picked = if found.is_some_and(|room| rooms::is_low_priority(&room)) {
			PickedList::LowPriority
		} else {
			active.room_filter.borrow().space_rooms.iter()
				.find(|(_, rooms)| rooms.iter().any(|id| id.as_str() == room))
				.map_or(PickedList::Loose, |(space, _)| PickedList::Space(space.clone()))
		};
		let is_shown = active.room_filter.borrow().picked == picked;
		if !is_shown {
			self.events.send(json!({"event": "space-shown", "space": picked.name()}));
			self.show_list(picked);
		}
	}

	fn show_list(&mut self, picked: PickedList) {
		let Some(active) = &self.active else { return };
		active.room_filter.send_modify(|filter| filter.picked = picked.clone());
		self.joinable_rooms.abort();
		if let PickedList::Space(space) = picked {
			self.joinable_rooms.replace(active.follow_joinable_rooms(space, &self.events));
		}
	}

	fn follow_info_rooms(&mut self, room: &matrix_sdk::Room) {
		let Some(active) = &self.active else { return };
		let is_listed = active.room_filter.borrow().picked == PickedList::Space(room.room_id().to_owned());
		if room.is_space() && !is_listed {
			self.info_rooms.replace(active.follow_joinable_rooms(room.room_id().to_owned(), &self.events));
		}
	}

	fn move_space(&mut self, space: String, order: Vec<String>) {
		let Some(active) = &self.active else { return };
		let Ok(space) = RoomId::parse(&space) else { return };
		let order: Vec<_> = order.iter().filter_map(|id| RoomId::parse(id).ok()).collect();
		spaces::show_order(&active.moved_spaces, order.clone());
		let task = spaces::save_order(active.client.clone(), space, order, active.moved_spaces.clone(), self.events.clone());
		self.spawn_in_turn("space order".to_owned(), task);
	}

	fn preview_space(&mut self, space: String) {
		self.space_preview.abort();
		if let (Some(client), Ok(space)) = (self.client(), RoomId::parse(&space)) {
			self.space_preview.replace(spaces::preview_space(client, space, self.events.clone()));
		}
	}

	async fn mark_read(&mut self, is_private: bool) {
		if let Some(open) = &mut self.open {
			open.seen = open.timeline.latest_event_id().await;
			// The first message of a thread belongs to the chat outside it, so a thread without replies has none to read
			if open.seen.is_some() && open.seen == open.thread {
				return;
			}
			let task = timeline::mark_read(open.timeline.clone(), open.seen.clone(), is_private, self.events.clone());
			self.spawn_action(task);
		}
	}

	fn send_gif(&mut self, code: &str, text: String, reply_to: String) {
		// The app hands back only what a "gifs" event brought
		let Ok(code) = serde_json::from_str::<gifs::Code>(code) else { return };
		self.send(timeline::Outgoing::Text { text: code.address.clone(), reply_to });
		self.spawn_action(gifs::count_sent(code, text, self.events.clone()));
	}

	fn load_media(&mut self, request: String) {
		if let Some(active) = &self.active {
			let task = media::load(active.client.clone(), request, self.events.clone());
			self.spawn_action(task);
		}
	}

	fn save_media(&mut self, request: String, target: media::Target) {
		if let Some(active) = &self.active {
			let task = media::save(active.client.clone(), request, target, self.events.clone());
			self.spawn_action(task);
		}
	}

	/// What the user sends next waits until the files are read, so it stays behind them
	fn send_files(&mut self, files: media::OutgoingFiles) {
		let room = files.room.clone();
		if self.find_room(&room).is_none() {
			files.give_back(&self.events);
			return self.events.notice(gettext("This chat is not available."));
		}
		self.reading.retain(|_, reading| !reading.is_closed());
		let mut reading = Vec::with_capacity(files.files.len());
		for number in &files.files {
			let (read, file) = media::Reading::new(*number);
			self.reading.insert(*number, read);
			reading.push(file);
		}
		self.act_on_room(&room, Self::SENDS, |room, events| media::send(room, files, reading, events));
	}

	fn act_on_recovery<T: Future<Output = ()> + Send + 'static>(&mut self,
		action: impl FnOnce(Client, recovery::Setup, EventSink) -> T) {
		if let Some(active) = &self.active {
			let task = action(active.client.clone(), active.recovery_setup.clone(), self.events.clone());
			self.spawn_action(task);
		}
	}

	fn start_over(&mut self, password: String) {
		let (sender, called_off) = oneshot::channel();
		if let Some(active) = &mut self.active {
			active.start_over = Some(sender);
		}
		self.act_on_recovery(|client, setup, events| recovery::start_over(client, password, called_off, setup, events));
	}

	fn call_off_start_over(&mut self) {
		if let Some(active) = &mut self.active {
			active.start_over = None;
		}
	}

	async fn stop(&mut self) {
		/// A server that does not answer must not keep the app from quitting
		const LAST_REQUEST: Duration = Duration::from_secs(1);
		/// Large files take a while until the store has them, from where they go out the next time
		const LAST_SEND: Duration = Duration::from_secs(10);
		const LAST_WORDS: Duration = Duration::from_secs(3);
		// Files that are not read yet now never come
		self.reading.clear();
		let (sends, others): (Vec<_>, Vec<_>) = self.turns.drain().partition(|(turn, _)| turn.ends_with(Self::SENDS));
		let leaving = self.leave_chat();
		let last_requests = async {
			if let Some(leaving) = leaving {
				leaving.await;
			}
			join_all(others.into_iter().map(|(_, turn)| turn)).await;
		};
		let last_sends = join_all(sends.into_iter().map(|(_, turn)| turn));
		self.forgotten_calls.end().await;
		let call = self.call.take();
		let last_words = async {
			if let Some(call) = call {
				call.leave().await;
			}
		};
		let _ = tokio::join!(
			tokio::time::timeout(LAST_REQUEST, last_requests),
			tokio::time::timeout(LAST_SEND, last_sends),
			tokio::time::timeout(LAST_WORDS, last_words),
		);
		self.actions.shutdown().await;
		self.directory_search.abort();
		self.invitee_search.abort();
		self.mention_search.abort();
		self.gif_search.abort();
		self.presence_change.end().await;
		self.message_search.abort();
		self.space_chats.abort();
		self.browsing.abort();
		self.reader_search.abort();
		self.reactor_search.abort();
		self.person.abort();
		self.devices.abort();
		for (_, mut sign_out) in self.device_sign_outs.drain() {
			sign_out.abort();
		}
		for (_, mut list) in self.member_lists.drain() {
			list.task.abort();
		}
		self.access.abort();
		self.info_rooms.abort();
		self.joinable_rooms.abort();
		self.space_preview.abort();
		self.signing_in.end().await;
		if let Some(active) = self.active.take() {
			active.stop(&self.events).await;
		}
	}

	async fn forget_account(&mut self) {
		self.stop().await;
		if let Err(error) = self.files.forget() {
			self.events.notice_failure(gettext("The old account could not be removed."), error);
		}
		just_read::clear();
		send_state(&self.events, "signed-out", None);
	}

	/// The server ended the session, so the keys that never reached the backup exist only here, and they wait for the
	/// user's next sign in
	async fn end_lost_session(&mut self) {
		if let Some(client) = self.client() && let Some(user) = client.user_id() {
			let kept = KeptKeys { user: user.to_string(), passphrase: SessionFiles::new_passphrase() };
			let exported = client.encryption().export_room_keys(self.files.kept_keys_export(), &kept.passphrase, |_| true).await;
			let saved = exported.map_err(|error| error.to_string())
				.and_then(|()| self.files.save_kept_keys(&kept).map_err(|error| error.to_string()));
			if let Err(error) = saved {
				self.events.log(&format!("the keys of the ended session could not be kept: {error}"));
			}
		}
		self.forget_account().await;
	}

	async fn sign_out(&mut self) {
		const LONGEST_BACKUP: Duration = Duration::from_secs(30);
		const LONGEST_FAREWELL: Duration = Duration::from_secs(5);
		let client = self.client();
		if let Some(client) = &client {
			// Signing out ends this device, so the keys of messages it sent must reach the backup first
			let backups = client.encryption().backups();
			if backups.are_enabled().await {
				match tokio::time::timeout(LONGEST_BACKUP, backups.wait_for_steady_state()).await {
					Ok(Ok(())) => {}
					Ok(Err(error)) => self.events.log(&format!("the last keys did not reach the backup: {error}")),
					Err(_) => self.events.log("the last keys did not reach the backup in time"),
				}
			}
		}
		// What still runs would take the ended session for one that the server ended
		self.stop().await;
		if let Some(client) = client {
			match tokio::time::timeout(LONGEST_FAREWELL, client.logout()).await {
				Ok(Ok(())) => {}
				Ok(Err(error)) => self.events.log(&format!("the server did not hear the sign out: {error}")),
				Err(_) => self.events.log("the server did not hear the sign out in time"),
			}
		}
		if let Err(error) = self.files.forget_kept_keys() {
			self.events.log(&format!("the kept keys could not be removed: {error}"));
		}
		self.forget_account().await;
	}
}

/// # Safety
/// The text must end in a zero byte
unsafe fn read_text(text: *const c_char) -> String {
	// SAFETY: the caller promises a string that ends in a zero byte
	unsafe { CStr::from_ptr(text) }.to_string_lossy().into_owned()
}

/// Opens the account saved in the folder, if any, and reports through the callback from then on
///
/// # Safety
/// The folder must be a string ending in a zero byte, and the callback and its data must stay valid until
/// engine_free has returned
#[unsafe(no_mangle)]
pub unsafe extern "C" fn engine_new(folder: *const c_char, callback: EventCallback, data: *mut c_void) -> *mut Engine {
	// A message may nest its HTML thousands of tags deep, which matrix-sdk and ruma-html walk by recursion
	const STACK: usize = 32 * 1024 * 1024;
	let runtime =
		tokio::runtime::Builder::new_multi_thread().enable_all().thread_name("engine").thread_stack_size(STACK).build();
	let Ok(runtime) = runtime else { return std::ptr::null_mut() };
	// The libraries bring two of these, and the ones that do not pick one need the app to. A second engine finds it chosen
	let _ = rustls::crypto::aws_lc_rs::default_provider().install_default();
	// SAFETY: passed on from the caller
	let folder = unsafe { read_text(folder) };
	let (commands, receiver) = unbounded_channel();
	let events = EventSink::new(callback, data);
	let media = Media { desk: Arc::new(LazyDesk::new(Desk::new)), gallery: Arc::new(Gallery::new(events.clone())) };
	let worker = Worker {
		events: events.clone(),
		media: media.clone(),
		call: None,
		forgotten_calls: LatestTask::default(),
		files: SessionFiles::new(Path::new(&folder)),
		commands: commands.clone(),
		presence: None,
		presence_change: LatestTask::default(),
		active: None,
		open: None,
		actions: JoinSet::new(),
		shown: watch::Sender::default(),
		directory_search: LatestTask::default(),
		invitee_search: LatestTask::default(),
		mention_search: LatestTask::default(),
		gif_search: LatestTask::default(),
		message_search: LatestTask::default(),
		part_search: LatestTask::default(),
		space_chats: LatestTask::default(),
		browsing: LatestTask::default(),
		browse_more: Arc::default(),
		device_sign_outs: HashMap::default(),
		member_lists: HashMap::default(),
		reader_search: LatestTask::default(),
		reactor_search: LatestTask::default(),
		person: LatestTask::default(),
		devices: LatestTask::default(),
		access: LatestTask::default(),
		joinable_rooms: LatestTask::default(),
		info_rooms: LatestTask::default(),
		space_preview: LatestTask::default(),
		preview: LatestTask::default(),
		preview_requests: None,
		server_check: LatestTask::default(),
		signing_in: LatestTask::default(),
		turns: HashMap::new(),
		reading: HashMap::new(),
	};
	runtime.spawn(worker.run(receiver));
	Box::into_raw(Box::new(Engine { runtime, commands, events, media }))
}

/// Queues a command, which takes effect after every command sent before it
///
/// # Safety
/// The engine must come from engine_new, and the command must be a GVariant, which is sunk if it is floating
#[unsafe(no_mangle)]
pub unsafe extern "C" fn engine_send(engine: *mut Engine, command: *mut glib::ffi::GVariant) {
	// SAFETY: the caller passes an engine from engine_new and a GVariant
	let (engine, command): (&Engine, Variant) = unsafe { (&*engine, from_glib_none(command)) };
	match serde_json::from_value::<Command>(variant::from_variant(&command)) {
		// The worker only ends when the engine is freed, so the queue is always open here
		Ok(command) => drop(engine.commands.send(command)),
		// The command itself may hold a password or a message, so only the error is logged
		Err(error) => engine.events.log(&format!("an unreadable command was dropped: {error}")),
	}
}

fn count(letters: usize) -> u32 {
	u32::try_from(letters).unwrap_or(u32::MAX)
}

fn describe_change(change: Option<Change>) -> *mut glib::ffi::GVariant {
	change.map_or(std::ptr::null_mut(), |Change { place, removed, words, selection }| {
		(count(place), count(removed), words, count(selection.start), count(selection.end)).to_variant().into_glib_ptr()
	})
}

/// # Safety
/// The text must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn format_apply(
	text: *const c_char, start: u32, end: u32, format: *const c_char,
) -> *mut glib::ffi::GVariant {
	// SAFETY: passed on from the caller
	let (text, format) = unsafe { (read_text(text), read_text(format)) };

	describe_change(formatting::apply(&text, start as usize..end as usize, &format))
}

/// # Safety
/// The text must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn format_continue_line(text: *const c_char, cursor: u32) -> *mut glib::ffi::GVariant {
	// SAFETY: passed on from the caller
	let text = unsafe { read_text(text) };

	describe_change(formatting::continue_line(&text, cursor as usize))
}

/// # Safety
/// The text must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn action_write(text: *const c_char) -> *mut c_char {
	// SAFETY: passed on from the caller
	let text = unsafe { read_text(text) };
	let words = text.trim();
	let is_new = words.split_whitespace().next().is_some_and(|word| word != emphasis::ACTION.trim_end());

	is_new.then(|| format!("{}{words}", emphasis::ACTION)).to_glib_full()
}

/// # Safety
/// The text must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn link_find(text: *const c_char, start: u32, end: u32) -> *mut glib::ffi::GVariant {
	// SAFETY: passed on from the caller
	let text = unsafe { read_text(text) };
	let formatting::Link { place, words, address } = formatting::find_link(&text, start as usize..end as usize);

	(count(place.start), count(place.len()), words, address).to_variant().into_glib_ptr()
}

/// # Safety
/// Both texts must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn link_write(words: *const c_char, address: *const c_char) -> *mut c_char {
	// SAFETY: passed on from the caller
	let (words, address) = unsafe { (read_text(words), read_text(address)) };

	formatting::write_link(&words, &address).to_glib_full()
}

/// # Safety
/// The text must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn table_find(text: *const c_char, start: u32, end: u32) -> *mut glib::ffi::GVariant {
	// SAFETY: passed on from the caller
	let text = unsafe { read_text(text) };
	let (columns, cells) = tables::find_table(&text, start as usize..end as usize);

	(count(columns), cells).to_variant().into_glib_ptr()
}

/// # Safety
/// The text must end in a zero byte, and the table must be a GVariant, which is sunk if it is floating
#[unsafe(no_mangle)]
pub unsafe extern "C" fn table_write(
	text: *const c_char, start: u32, end: u32, table: *mut glib::ffi::GVariant,
) -> *mut glib::ffi::GVariant {
	// SAFETY: passed on from the caller
	let (text, table): (_, Variant) = unsafe { (read_text(text), from_glib_none(table)) };

	describe_change(table.get::<(u32, Vec<String>)>().map(|(columns, cells)| {
		tables::write_table(&text, start as usize..end as usize, columns as usize, &cells)
	}))
}

/// # Safety
/// The text must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn format_finish(text: *const c_char, cursor: u32) -> *mut glib::ffi::GVariant {
	// SAFETY: passed on from the caller
	let text = unsafe { read_text(text) };

	describe_change(emphasis::finish(&text, cursor as usize))
}

/// # Safety
/// The text must end in a zero byte
#[unsafe(no_mangle)]
pub unsafe extern "C" fn message_count_left(text: *const c_char, is_edit: glib::ffi::gboolean,
	is_encrypted: glib::ffi::gboolean) -> i64 {
	// SAFETY: passed on from the caller
	let text = unsafe { read_text(text) };

	length::count_left(&text, is_edit != 0, is_encrypted != 0)
}

/// Stops syncing and ends every task, after which the callback is never called again
///
/// # Safety
/// The engine must come from engine_new, and is gone afterwards
#[unsafe(no_mangle)]
pub unsafe extern "C" fn engine_free(engine: *mut Engine) {
	if engine.is_null() {
		return;
	}
	// SAFETY: the caller passes an engine from engine_new and never uses it again
	let engine = unsafe { Box::from_raw(engine) };
	let (done, stopped) = oneshot::channel();
	if engine.commands.send(Command::Stop(done)).is_ok() {
		// An error means the worker already ended, which is as good as stopped
		let _ = engine.runtime.block_on(stopped);
	}
}
