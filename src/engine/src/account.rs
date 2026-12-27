//! What the user decides about the whole account: its password, its page on the server and who may invite them

use futures_util::{StreamExt, pin_mut};
use matrix_sdk::{
	Client, Error,
	ruma::{
		api::{FeatureFlag, MatrixVersion},
		events::invite_permission_config::{InvitePermissionAction, InvitePermissionConfigEventContent},
	},
};
use serde_json::json;

use crate::{confirmation::confirm, devices::list_devices, events::EventSink, texts::gettext};

/// The server's own page for the account, which a server that signs in by password lacks
async fn find_page(client: &Client) -> Option<String> {
	client.oauth().full_session()?;
	let metadata = client.oauth().cached_server_metadata().await.ok()?;

	metadata.account_management_uri.map(|uri| uri.to_string())
}

/// Older servers keep the choice and still let every invite through
async fn can_refuse_invites(client: &Client) -> bool {
	let feature = FeatureFlag::from("org.matrix.msc4380.stable");
	let versions = client.server_versions().await.unwrap_or_default();

	versions.iter().any(|version| *version >= MatrixVersion::V1_18)
		|| client.unstable_features().await.is_ok_and(|features| features.contains(&feature))
}

/// Sends what the account offers in an "account" event, and again whenever another device changes who may invite
pub async fn follow_account(client: Client, events: EventSink) {
	let has_page = find_page(&client).await.is_some();
	let can_change_password = !has_page && client.homeserver_capabilities().can_change_password().await.unwrap_or(false);
	let can_refuse_invites = can_refuse_invites(&client).await;
	let account = client.account();
	let (mut config, changes) = match account.observe_invite_permission_config().await {
		Ok(observed) => observed,
		Err(error) => return events.log(&format!("who may invite is unknown: {error}")),
	};

	pin_mut!(changes);
	loop {
		let action = config.and_then(|config| config.default_action);
		events.send(json!({"event": "account", "has-page": has_page, "can-change-password": can_change_password,
			"can-refuse-invites": can_refuse_invites, "takes-invites": action != Some(InvitePermissionAction::Block)}));
		config = changes.next().await;
		if config.is_none() {
			return;
		}
	}
}

pub async fn open_page(client: Client, events: EventSink) {
	match find_page(&client).await {
		Some(uri) => events.send(json!({"event": "account-page", "uri": uri})),
		None => events.notice(gettext("The server's page could not be found.\nTry again in a moment.")),
	}
}

pub async fn set_takes_invites(client: Client, takes_invites: bool, events: EventSink) {
	let mut config = InvitePermissionConfigEventContent::new();

	config.default_action = (!takes_invites).then_some(InvitePermissionAction::Block);
	if let Err(error) = client.account().set_invite_permission_config(config).await {
		events.notice_failure(gettext("The setting could not be saved.\nCheck your connection and try again."), error);
		events.send(json!({"event": "account", "takes-invites": !takes_invites}));
	}
}

/// The server also signs the user's other devices out
pub async fn change_password(client: Client, old: String, new: String, events: EventSink) {
	let account = client.account();
	let message = match confirm(&client, old, &events, |answer| account.change_password(&new, answer)).await {
		Ok(_) => gettext("Password changed"),
		// The server asks again only when the password was wrong
		Err(error) if error.as_uiaa_response().is_some() => events.plain(gettext("The old password is wrong."), error),
		Err(error @ Error::Timeout) => events.plain(gettext("You did not confirm the new password.\nTry again."), error),
		Err(error) => events.plain(gettext("The password could not be changed.\nTry another one."), error),
	};
	events.notice(message);
	list_devices(&client, &events).await;
}
