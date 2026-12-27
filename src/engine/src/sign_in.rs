//! Signing in, the modern way where the server offers it: the server's own page in the browser, which also makes
//! new accounts. Servers without one take a username and password, or leave it to the page of another service.

use std::path::Path;

use matrix_sdk::{
	Client,
	authentication::oauth::{
		ClientRegistrationData,
		error::OAuthAuthorizationCodeError,
		registration::{ApplicationType, ClientMetadata, Localized, OAuthGrantType},
	},
	reqwest::Url,
	ruma::{
		api::{
			client::discovery::get_authorization_server_metadata::v1::Prompt, client::session::get_login_types::v3::LoginType,
			error::ErrorKind,
		},
		serde::Raw,
	},
	utils::local_server::{LocalServerBuilder, LocalServerResponse},
};
use serde_json::json;

use crate::{client_builder, events::EventSink, texts::{gettext, gettext_f, marked}};

/// How the server signs people in, which decides what the sign in page asks for
pub enum ServerKind {
	/// Its own page in the browser, which can also make accounts when `can_create` says so
	Web { can_create: bool },
	Password,
	/// The page of another service in the browser, such as the one of a company, on a server that takes no passwords
	Sso,
}

/// What the user signs in with
pub enum Way {
	Password { user: String, password: String },
	/// The page that the server names in the browser, which makes a new account when `create` is true
	Web { create: bool },
}

/// A user ID names its own server, so "@alice:example.org" needs no server of its own
fn choose_server(server: &str, user: &str) -> String {
	match (server.trim(), user.trim().strip_prefix('@').and_then(|id| id.split_once(':'))) {
		("", Some((_, from_user))) => from_user.to_owned(),
		(server, _) => server.to_owned(),
	}
}

/// Finds the server behind a name such as matrix.org, or a full address
async fn find_server(builder: matrix_sdk::ClientBuilder, server: &str, events: &EventSink) -> Result<Client, String> {
	match builder.server_name_or_homeserver_url(server.trim()).build().await {
		Ok(client) => Ok(client),
		Err(matrix_sdk::ClientBuildError::Http(_) | matrix_sdk::ClientBuildError::AutoDiscovery(_)) => {
			Err(gettext_f("No Matrix server answers at {server}.\nCheck the name and your internet connection.",
				&[("server", server.trim())]))
		}
		Err(error) => Err(events.plain(gettext("The account could not be prepared.\nTry again."), error)),
	}
}

async fn find_kind(client: &Client) -> Option<ServerKind> {
	if let Ok(metadata) = client.oauth().server_metadata().await {
		return Some(ServerKind::Web { can_create: metadata.prompt_values_supported.contains(&Prompt::Create) });
	}
	find_login_kind(client).await
}

/// The kind of a server without a page of its own
pub async fn find_login_kind(client: &Client) -> Option<ServerKind> {
	let flows = client.matrix_auth().get_login_types().await.ok()?.flows;

	if flows.iter().any(|flow| matches!(flow, LoginType::Password(_))) {
		return Some(ServerKind::Password);
	}
	flows.iter().any(|flow| matches!(flow, LoginType::Sso(_))).then_some(ServerKind::Sso)
}

/// Tells the app how the server signs people in, as "web" or "password", or "none" with the reason. The answer
/// names the server it is for, so the app drops answers about a server the user already changed
pub async fn check_server(server: String, events: EventSink) {
	let (kind, can_create, message) = match find_server(Client::builder(), &server, &events).await {
		Err(message) => ("none", false, message),
		Ok(client) => match find_kind(&client).await {
			Some(ServerKind::Web { can_create }) => ("web", can_create, String::new()),
			Some(ServerKind::Sso) => ("web", false, String::new()),
			Some(ServerKind::Password) => ("password", false, String::new()),
			None => ("none", false, gettext_f("{server} does not let apps sign in.", &[("server", server.trim())])),
		},
	};
	events.send(json!({"event": "server", "server": server, "kind": kind, "can-create": can_create, "message": message}));
}

/// How the server names the app and its device to the user
struct App;

impl App {
	const NAME: &str = "Crimson Chat";
}

/// An unknown failure keeps its detail in the log, since the user can do nothing with it
fn describe_error(error: &matrix_sdk::Error, events: &EventSink) -> String {
	match error.client_api_error_kind() {
		Some(ErrorKind::UserDeactivated) => gettext("This account was closed."),
		Some(ErrorKind::LimitExceeded { .. }) => gettext("Too many attempts.\nWait a minute and try again."),
		_ => events.plain(gettext("Could not sign in.\nCheck your connection and try again."), error),
	}
}

fn describe_password_error(error: &matrix_sdk::Error, events: &EventSink) -> String {
	match error.client_api_error_kind() {
		Some(ErrorKind::Forbidden { .. }) => gettext("The username or password is wrong."),
		_ => describe_error(error, events),
	}
}

async fn sign_in_with_password(client: &Client, user: &str, password: &str, events: &EventSink)
	-> Result<(), String> {
	client
		.matrix_auth()
		.login_username(user.trim(), password)
		.initial_device_display_name(App::NAME)
		.send()
		.await
		.map(|_| ())
		.map_err(|error| describe_password_error(&error, events))
}

/// What the server shows about the app on its sign in page. The project page must be https, and the redirect is
/// a port on this computer, which native apps may use without registering each port
fn client_metadata(redirect: Url) -> Result<Raw<ClientMetadata>, Box<dyn std::error::Error>> {
	const PROJECT_PAGE: &str = "https://github.com/Crimson-Org/crimson-chat";
	let page = Url::parse(PROJECT_PAGE)?;
	let mut metadata = ClientMetadata::new(
		ApplicationType::Native,
		vec![OAuthGrantType::AuthorizationCode { redirect_uris: vec![redirect] }],
		Localized::new(page, []),
	);
	metadata.client_name = Some(Localized::new(App::NAME.to_owned(), []));
	Ok(Raw::new(&metadata)?)
}

fn describe_web_error(error: &matrix_sdk::Error, events: &EventSink) -> String {
	match error {
		matrix_sdk::Error::OAuth(error)
			if matches!(error.as_ref(), matrix_sdk::authentication::oauth::OAuthError::AuthorizationCode(
				OAuthAuthorizationCodeError::Cancelled
			)) =>
		{
			gettext("Signing in was cancelled on the server's page.")
		}
		error => describe_error(error, events),
	}
}

const UNFINISHED: &str = marked("You did not finish signing in.\nTry again.");

/// The page the browser shows once the server sends the user back, so they know to return to the app
fn finished_page() -> LocalServerResponse {
	let title = gettext("You are signed in");
	let advice = gettext("Go back to Crimson Chat.\nYou can close this page.").replace('\n', "<br>");

	LocalServerResponse::Html(format!(
		"<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Crimson Chat</title></head>\
		<body style=\"font: 18px sans-serif; text-align: center; margin-top: 20vh\">\
		<h1>{title}</h1><p>{advice}</p></body></html>"
	))
}

/// Opens the server's own page in the browser through the app, and signs in once the browser comes back to a port
/// on this computer. `create` opens the page that makes a new account instead
async fn sign_in_on_web(client: &Client, create: bool, events: &EventSink) -> Result<(), String> {
	let (redirect, came_back) = LocalServerBuilder::new()
		.response(finished_page())
		.spawn()
		.await
		.map_err(|error| {
			events.log(&format!("no port for the browser to come back to: {error}"));
			gettext("Could not sign in.\nRestart the app and try again.")
		})?;
	let metadata = client_metadata(redirect.clone())
		.map_err(|error| events.plain(gettext("Could not sign in.\nRestart the app and try again."), error))?;
	let mut login = client.oauth().login(redirect, None, Some(ClientRegistrationData::from(metadata)), None);
	if create {
		login = login.prompt(vec![Prompt::Create]);
	}
	let page = login.build().await.map_err(|error| {
		events.log(&format!("the server's sign in page did not answer: {error}"));
		gettext("Could not reach the server.\nTry again in a moment.")
	})?;
	events.send(json!({"event": "open-page", "uri": page.url.to_string()}));
	let Some(answer) = came_back.await else {
		return Err(gettext(UNFINISHED));
	};
	client.oauth().finish_login(answer.into()).await.map_err(|error| describe_web_error(&error, events))
}

/// Does the same on the page of the service that a server without passwords leaves the sign in to
async fn sign_in_with_sso(client: &Client, events: &EventSink) -> Result<(), String> {
	client
		.matrix_auth()
		.login_sso(|page| async move {
			events.send(json!({"event": "open-page", "uri": page}));
			Ok(())
		})
		.server_builder(LocalServerBuilder::new().response(finished_page()))
		.initial_device_display_name(App::NAME)
		.send()
		.await
		.map(drop)
		.map_err(|error| match error {
			// The browser came back without what the sign in needs
			matrix_sdk::Error::Io(error) => events.plain(gettext(UNFINISHED), error),
			error => describe_error(&error, events),
		})
}

/// Signs in with a new store in the folder, or tells why not
pub async fn sign_in(store: &Path, passphrase: &str, server: &str, way: Way, events: &EventSink) -> Result<Client, String> {
	let builder = client_builder(store, passphrase)
		.await
		.map_err(|error| events.plain(gettext("The account could not be prepared.\nTry again."), error))?;
	let client = match way {
		Way::Password { user, password } => {
			let client = find_server(builder, &choose_server(server, &user), events).await?;
			sign_in_with_password(&client, &user, &password, events).await?;
			client
		}
		Way::Web { create } => {
			let client = find_server(builder, server, events).await?;
			match find_kind(&client).await {
				Some(ServerKind::Sso) => sign_in_with_sso(&client, events).await?,
				_ => sign_in_on_web(&client, create, events).await?,
			}
			client
		}
	};
	Ok(client)
}
