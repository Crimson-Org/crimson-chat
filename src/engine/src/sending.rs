//! What may leave for a chat. The library refuses to encrypt for someone who changed their keys, but only until the user
//! compares emoji with them again, since the request itself has to go out. It also gives up a message that this device
//! sends before it is confirmed. So the send queue of each chat starts closed, and only this opens it, once this device and
//! everyone in the chat can be trusted

use std::{collections::{BTreeSet, HashSet}, sync::{Arc, LazyLock}};

use futures_util::StreamExt;
use matrix_sdk::{
	Client, Error, Room,
	encryption::{VerificationState, identities::UserIdentity},
	ruma::{
		OwnedRoomId, OwnedUserId, UserId,
		events::room::{
			encryption::SyncRoomEncryptionEvent,
			member::{MembershipState, SyncRoomMemberEvent},
		},
	},
	send_queue::{LocalEchoContent, RoomSendQueueUpdate, SendQueueUpdate},
	store::{QueueWedgeError, QueuedRequest},
};
use matrix_sdk_ui::sync_service::{State, SyncService};
use tokio::{
	sync::{Mutex, broadcast::error::RecvError, mpsc::{UnboundedReceiver, UnboundedSender, unbounded_channel}, watch},
	task::JoinSet,
	time::{Instant, sleep_until},
};

use crate::{events::EventSink, kept::Kept, patience::Patience, people::{follow_identities, name_person}, recovery::has_identity,
	refused::{settle, to_error}, room_names::name_room, rooms::list_anew, texts::{gettext, gettext_f}};

/// The chats whose queue is open. Held while one opens or closes and while someone is doubted or trusted, so none opens on
/// an old answer. Nothing that waits for the server happens meanwhile
fn open_chats() -> &'static Mutex<HashSet<OwnedRoomId>> {
	static OPEN: LazyLock<Mutex<HashSet<OwnedRoomId>>> = LazyLock::new(Default::default);
	&OPEN
}

/// The people whom the user confirmed, who changed their keys since, and whom the user compares emoji with again. The
/// library forgets them once the request goes out
fn doubted() -> &'static Kept<BTreeSet<OwnedUserId>> {
	static DOUBTED: Kept<BTreeSet<OwnedUserId>> = Kept::new(b"crimson.doubted");
	&DOUBTED
}

/// Hears each time that someone is doubted or trusted again
pub fn follow_doubts() -> watch::Receiver<BTreeSet<OwnedUserId>> {
	doubted().follow()
}

/// Closes the queue of a chat that others may read from now on, and asks for another look at it
async fn close(room: Room, closed: UnboundedSender<OwnedRoomId>) {
	if open_chats().lock().await.remove(room.room_id()) {
		room.send_queue().set_enabled(false);
		// Nobody listens once the session ends
		let _ = closed.send(room.room_id().to_owned());
	}
}

/// Closes every queue before the sync starts. Gives the chats that close later, since someone doubted joined or encryption
/// began
pub async fn start(client: &Client) -> matrix_sdk::Result<UnboundedReceiver<OwnedRoomId>> {
	let (closed_by_member, closed) = unbounded_channel();
	let closed_by_encryption = closed_by_member.clone();

	doubted().load(client).await?;
	open_chats().lock().await.clear();
	client.send_queue().set_enabled(false).await;
	client.add_event_handler(move |event: SyncRoomMemberEvent, room: Room| {
		let is_here = matches!(event.membership(), MembershipState::Join | MembershipState::Invite);
		let is_doubted = is_here && doubted().get().contains(event.state_key());
		let closed = closed_by_member.clone();
		async move {
			if is_doubted {
				close(room, closed).await;
			}
		}
	});
	client.add_event_handler(move |_: SyncRoomEncryptionEvent, room: Room| close(room, closed_by_encryption.clone()));
	Ok(closed)
}

/// The new identity of someone whom the user confirmed by another one, or None
async fn find_violation(client: &Client, person: &UserId) -> matrix_sdk::Result<Option<UserIdentity>> {
	let identity = client.encryption().get_user_identity(person).await?;
	Ok(identity.filter(UserIdentity::has_verification_violation))
}

/// Lets the user compare emoji with someone who changed their keys, while nothing else goes out to them
pub async fn doubt(client: &Client, person: &UserId) -> matrix_sdk::Result<()> {
	let mut open = open_chats().lock().await;
	let Some(identity) = find_violation(client, person).await? else { return Ok(()) };

	doubted().change(client, |people| people.insert(person.to_owned())).await?;
	open.clear();
	client.send_queue().set_enabled(false).await;
	Ok(identity.withdraw_verification().await?)
}

/// Lets messages out to someone whose keys the emoji just proved
pub async fn trust(client: &Client, person: &UserId) -> matrix_sdk::Result<()> {
	let _open = open_chats().lock().await;
	doubted().change(client, |people| people.remove(person)).await.map(drop)
}

/// Goes on with someone who changed their keys as with anyone whom the user never confirmed
pub async fn accept(client: &Client, person: &UserId) -> matrix_sdk::Result<()> {
	if let Some(identity) = find_violation(client, person).await? {
		identity.withdraw_verification().await?;
	}
	trust(client, person).await
}

/// Someone whom the user has yet to confirm again, among the members of an encrypted chat that are known here
pub async fn find_doubted(room: &Room) -> matrix_sdk::Result<Option<OwnedUserId>> {
	let client = room.client();
	if !room.encryption_state().is_encrypted() {
		return Ok(None);
	}
	let people = doubted().get();
	for person in people {
		let identity = client.encryption().get_user_identity(&person).await?;
		let member = room.get_member_no_sync(&person).await?;
		let is_here = member
			.is_some_and(|member| matches!(member.membership(), MembershipState::Join | MembershipState::Invite));
		if is_here && !identity.is_some_and(|identity| identity.is_verified()) {
			return Ok(Some(person));
		}
	}
	Ok(None)
}

/// Asks the server for all that decides who reads the chat, as far as it is not known here
async fn load_readers(room: &Room) -> matrix_sdk::Result<()> {
	let is_anyone_doubted = !doubted().get().is_empty();

	if room.latest_encryption_state().await?.is_encrypted() && is_anyone_doubted {
		room.sync_members().await?;
	}
	Ok(())
}

/// Whether messages have to wait here before they go out to the chat, by what is known here
pub async fn is_held(room: &Room) -> matrix_sdk::Result<bool> {
	if !room.encryption_state().is_encrypted() {
		return Ok(false);
	}
	let is_confirmed = room.client().encryption().verification_state().get() == VerificationState::Verified;
	let is_unsure = !doubted().get().is_empty() && !room.are_members_synced();

	Ok(!is_confirmed || is_unsure || find_doubted(room).await?.is_some())
}

/// Whether a message that the library gave up may go out now, as far as that was about who is confirmed
async fn may_retry(client: &Client, refusal: &QueueWedgeError) -> matrix_sdk::Result<bool> {
	match refusal {
		QueueWedgeError::CrossVerificationRequired => Ok(true),
		QueueWedgeError::IdentityViolations { users } => {
			for person in users {
				if find_violation(client, person).await?.is_some() {
					return Ok(false);
				}
			}
			Ok(true)
		}
		_ => Ok(false),
	}
}

/// Tries the messages again that the library gave up while someone was not confirmed
async fn retry_refused(room: &Room) -> matrix_sdk::Result<()> {
	let (echoes, _) = room.send_queue().subscribe().await.map_err(to_error)?;

	for echo in echoes {
		if let LocalEchoContent::Event { send_error: Some(refusal), send_handle, .. } = echo.content
			&& may_retry(&room.client(), &refusal).await?
		{
			send_handle.unwedge().await.map_err(to_error)?;
		}
	}
	Ok(())
}

/// Whether a message that failed holds back everything after it, or None when none is there to go out
async fn find_blocked(room: &Room) -> matrix_sdk::Result<Option<bool>> {
	let requests = room.client().state_store().load_send_queue_requests(room.room_id()).await?;
	Ok(requests.first().map(QueuedRequest::is_wedged))
}

pub async fn is_blocked(room: &Room) -> matrix_sdk::Result<bool> {
	Ok(find_blocked(room).await?.unwrap_or_default())
}

/// Whether something is next to go out to the chat
async fn has_waiting(room: &Room) -> matrix_sdk::Result<bool> {
	Ok(match find_blocked(room).await? {
		Some(is_blocked) => !is_blocked,
		None => !room.client().state_store().load_dependent_queued_requests(room.room_id()).await?.is_empty(),
	})
}

/// Closes the queue of the chat, and opens it for what waits once everyone who reads it can be trusted. It never stays open
/// for nothing, since the next message would go out before anyone looked at who reads the chat by then
async fn review(room: Room, events: EventSink) -> matrix_sdk::Result<()> {
	open_chats().lock().await.remove(room.room_id());
	room.send_queue().set_enabled(false);
	settle(room.clone(), None, events.clone()).await?;
	load_readers(&room).await?;
	let mut open = open_chats().lock().await;
	if is_held(&room).await? {
		return Ok(());
	}
	retry_refused(&room).await?;
	if has_waiting(&room).await? {
		open.insert(room.room_id().to_owned());
		room.send_queue().set_enabled(true);
	}
	Ok(())
}

/// The chats where something waits
async fn list_waiting(client: &Client, events: &EventSink) -> Vec<Room> {
	let ids = client.state_store().load_rooms_with_unsent_requests().await.unwrap_or_else(|error| {
		events.log(&format!("the chats with waiting messages are unknown: {error}"));
		Vec::new()
	});
	ids.iter().filter_map(|id| client.get_room(id)).collect()
}

/// Lets out what waits in the chat, such as after a failure, which closes its queue
pub async fn resume(room: &Room, events: &EventSink) {
	if let Err(error) = review(room.clone(), events.clone()).await {
		events.log(&format!("messages wait: {error}"));
	}
}

/// Tells about a message that the library refused to send to someone who changed their keys, since its chat may not be open
async fn tell_violation(room: &Room, failure: &Error, events: &EventSink) {
	let QueueWedgeError::IdentityViolations { users } = QueueWedgeError::from(failure) else { return };
	let (_, person) = name_person(room, users.into_iter().next()).await;
	let name = name_room(room);

	events.notice(gettext_f("{person} is no longer confirmed.\nYour message in {name} was not sent.",
		&[("person", &person), ("name", &name)]));
}

/// Opens the queue of a chat for each message that the user sends, and all of them when the answer may be another one
pub async fn follow_sending(client: Client, sync: Arc<SyncService>, mut closed: UnboundedReceiver<OwnedRoomId>,
	events: EventSink) {
	let mut updates = client.send_queue().subscribe();
	let mut confirmations = client.encryption().verification_state();
	let mut identities = follow_identities(&client, &events).await;
	let mut doubts = follow_doubts();
	let mut reviews = JoinSet::new();
	let mut patience = Patience::new();
	let mut retry = None;
	let mut connection = sync.state();

	// The state that is there already counts too
	connection.reset();
	loop {
		// Each chat is looked at on its own, since the server may take long over one of them
		let rooms = tokio::select! {
			update = updates.recv() => match update {
				Ok(SendQueueUpdate { update: RoomSendQueueUpdate::MediaUpload { .. }, .. }) => continue,
				// A passing failure, such as a server with too much to do, closes a queue without a word
				Ok(SendQueueUpdate { update: RoomSendQueueUpdate::SendError { is_recoverable: true, .. }, .. }) => {
					retry.get_or_insert_with(|| Instant::now() + patience.take_next());
					continue;
				}
				Ok(SendQueueUpdate { room_id, update: RoomSendQueueUpdate::SendError { transaction_id, error, .. } }) => {
					if let Some(room) = client.get_room(&room_id) {
						tell_violation(&room, &error, &events).await;
						reviews.spawn(settle(room, Some(transaction_id), events.clone()));
					}
					continue;
				}
				Ok(SendQueueUpdate { room_id, update }) => {
					let room = client.get_room(&room_id);
					match update {
						RoomSendQueueUpdate::SentEvent { .. } => patience = Patience::new(),
						RoomSendQueueUpdate::CancelledLocalEvent { .. } => {
							if let Some(room) = &room {
								list_anew(room).await;
							}
						}
						_ => {}
					}
					room.into_iter().collect()
				}
				Err(RecvError::Lagged(_)) => list_waiting(&client, &events).await,
				Err(RecvError::Closed) => return,
			},
			Some(room_id) = closed.recv() => client.get_room(&room_id).into_iter().collect(),
			state = confirmations.next() => match state {
				Some(_) => list_waiting(&client, &events).await,
				None => return,
			},
			Ok(()) = doubts.changed() => list_waiting(&client, &events).await,
			// Another device of the user may have proved someone
			Some(()) = identities.next() => list_waiting(&client, &events).await,
			state = connection.next() => match state {
				Some(State::Running) => list_waiting(&client, &events).await,
				Some(_) => continue,
				None => return,
			},
			() = sleep_until(retry.unwrap_or_else(Instant::now)), if retry.is_some() => {
				retry = None;
				list_waiting(&client, &events).await
			}
			Some(reviewed) = reviews.join_next() => {
				match reviewed {
					Ok(Ok(())) => {}
					Ok(Err(error)) => {
						events.log(&format!("messages wait: {error}"));
						retry.get_or_insert_with(|| Instant::now() + patience.take_next());
					}
					Err(error) => events.log(&format!("a chat was not looked at: {error}")),
				}
				continue;
			}
		};
		for room in rooms {
			reviews.spawn(review(room, events.clone()));
		}
	}
}

/// What the user has to do before a message goes out to a chat that is not open, and so does not show it, or None. It
/// answers at once, by what is known here
pub async fn find_block(room: &Room, events: &EventSink) -> Option<String> {
	let client = room.client();
	if !room.encryption_state().is_encrypted() {
		return None;
	}
	if client.encryption().verification_state().get() == VerificationState::Unverified && !has_identity(&client).await {
		return Some(gettext("Confirm this device first.\nThen you can write in encrypted chats."));
	}
	let doubted = find_doubted(room).await.unwrap_or_else(|error| {
		// The message waits in its queue then
		events.log(&format!("nobody knows yet whether the members are confirmed: {error}"));
		None
	});
	let (_, name) = name_person(room, Some(doubted?)).await;
	Some(gettext_f("{name} is no longer confirmed.\nOpen the chat to confirm them again.", &[("name", &name)]))
}
