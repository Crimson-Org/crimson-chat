//! Signing in, the modern way where the server offers it: the server's own page in the browser, which also makes
//! new accounts. Servers without one take a username and password, or leave it to the page of another service.

use std::{path::Path, time::Duration};

use matrix_sdk::{
	Client, ClientBuildError, ClientBuilder,
	authentication::oauth::{
		ClientRegistrationData,
		error::OAuthAuthorizationCodeError,
		registration::{ApplicationType, ClientMetadata, Localized, OAuthGrantType},
	},
	reqwest::Url,
	ruma::{
		api::{
			client::{
				discovery::get_authorization_server_metadata::v1::Prompt,
				session::get_login_types::v3::LoginType,
				uiaa::{EmailUserIdentifier, MatrixUserIdentifier, UserIdentifier},
			},
			error::ErrorKind,
		},
		serde::Raw,
	},
	utils::{UrlOrQuery, local_server::{LocalServerBuilder, LocalServerRedirectHandle, LocalServerResponse}},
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

/// The server that a full user ID such as @alice:example.org names
fn server_of_id(text: &str) -> Option<&str> {
	let (_, server) = text.trim().strip_prefix('@')?.split_once(':')?;

	(!server.is_empty()).then_some(server)
}

/// What the user typed to name their server: its name, its full address, or the user ID of someone on it
fn server_address(typed: &str) -> &str {
	server_of_id(typed).unwrap_or(typed.trim())
}

/// The server as texts name it, without the parts of an address that only programs need
fn server_name(typed: &str) -> &str {
	let address = server_address(typed);

	address.split_once("://").map_or(address, |(_, name)| name).trim_end_matches('/')
}

fn describe_no_answer(server: &str) -> String {
	gettext_f("No Matrix server answers at {server}.\nCheck the name and your internet connection.",
		&[("server", server_name(server))])
}

/// Gives up on a server that takes too long to tell about itself
async fn hurry<T>(server: &str, search: impl Future<Output = Result<T, String>>) -> Result<T, String> {
	const LONGEST_SEARCH: Duration = Duration::from_secs(20);

	tokio::time::timeout(LONGEST_SEARCH, search).await.unwrap_or_else(|_| Err(describe_no_answer(server)))
}

async fn find_server(builder: ClientBuilder, server: &str, events: &EventSink) -> Result<Client, String> {
	builder.server_name_or_homeserver_url(server_address(server)).build().await.map_err(|error| match error {
		ClientBuildError::Http(_) | ClientBuildError::AutoDiscovery(_) => describe_no_answer(server),
		ClientBuildError::InvalidServerName | ClientBuildError::Url(_) => {
			gettext("This is not the name of a server.\nA server has a name such as matrix.org.")
		}
		error => events.plain(gettext("The account could not be prepared.\nTry again."), error),
	})
}

async fn find_kind(client: &Client, server: &str) -> Result<ServerKind, String> {
	if let Ok(metadata) = client.oauth().server_metadata().await {
		return Ok(ServerKind::Web { can_create: metadata.prompt_values_supported.contains(&Prompt::Create) });
	}
	find_login_kind(client)
		.await
		.ok_or_else(|| gettext_f("{server} does not let apps sign in.", &[("server", server_name(server))]))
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
	let search = async { find_kind(&find_server(Client::builder(), &server, &events).await?, &server).await };
	let (kind, can_create, message) = match hurry(&server, search).await {
		Ok(ServerKind::Web { can_create }) => ("web", can_create, String::new()),
		Ok(ServerKind::Sso) => ("web", false, String::new()),
		Ok(ServerKind::Password) => ("password", false, String::new()),
		Err(message) => ("none", false, message),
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

fn describe_password_error(error: &matrix_sdk::Error, server: &str, events: &EventSink) -> String {
	match error.client_api_error_kind() {
		Some(ErrorKind::Forbidden { .. }) => {
			gettext_f("The username or password is wrong.\nCheck that {server} is your server.",
				&[("server", server_name(server))])
		}
		_ => describe_error(error, events),
	}
}

fn identify(user: &str) -> UserIdentifier {
	let user = user.trim().to_owned();

	if user.contains('@') && !user.starts_with('@') {
		UserIdentifier::Email(EmailUserIdentifier::new(user))
	} else {
		UserIdentifier::Matrix(MatrixUserIdentifier::new(user))
	}
}

async fn sign_in_with_password(client: &Client, server: &str, user: &str, password: &str, events: &EventSink)
	-> Result<(), String> {
	client
		.matrix_auth()
		.login_identifier(identify(user), password)
		.initial_device_display_name(App::NAME)
		.send()
		.await
		.map(|_| ())
		.map_err(|error| describe_password_error(&error, server, events))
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

/// The page the browser shows once the server sends the user back, signed in or not, so they know to return to the app
fn finished_page() -> LocalServerResponse {
	let title = gettext("Go back to Crimson Chat");
	let advice = gettext("You can close this page.");

	LocalServerResponse::Html(format!(
		"<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Crimson Chat</title></head>\
		<body style=\"font: 18px sans-serif; text-align: center; margin-top: 20vh\">\
		<h1>{title}</h1><p>{advice}</p></body></html>"
	))
}

/// Waits for the browser at a port on this computer, where the page sends it at the end of a sign in
struct Visit<'a> {
	redirect: Url,
	came_back: LocalServerRedirectHandle,
	events: &'a EventSink,
}

impl<'a> Visit<'a> {
	async fn prepare(events: &'a EventSink) -> Result<Self, String> {
		let (redirect, came_back) = LocalServerBuilder::new().response(finished_page()).spawn().await.map_err(|error| {
			events.log(&format!("no port for the browser to come back to: {error}"));
			gettext("Could not sign in.\nRestart the app and try again.")
		})?;

		Ok(Self { redirect, came_back, events })
	}

	/// Opens the page in the browser through the app, and returns what the browser came back with. An empty page tells
	/// the app that it did
	async fn open(self, page: &str) -> Result<UrlOrQuery, String> {
		self.events.send(json!({"event": "open-page", "uri": page}));
		let answer = self.came_back.await.ok_or_else(|| gettext(UNFINISHED))?;
		self.events.send(json!({"event": "open-page", "uri": ""}));

		Ok(answer.into())
	}
}

fn describe_no_page(error: impl std::fmt::Display, events: &EventSink) -> String {
	events.log(&format!("the server's sign in page did not answer: {error}"));
	gettext("Could not reach the server.\nTry again in a moment.")
}

/// Signs in on the server's own page. `create` opens the page that makes a new account instead
async fn sign_in_on_web(client: &Client, create: bool, events: &EventSink) -> Result<(), String> {
	let visit = Visit::prepare(events).await?;
	let metadata = client_metadata(visit.redirect.clone())
		.map_err(|error| events.plain(gettext("Could not sign in.\nRestart the app and try again."), error))?;
	let mut login =
		client.oauth().login(visit.redirect.clone(), None, Some(ClientRegistrationData::from(metadata)), None);
	if create {
		login = login.prompt(vec![Prompt::Create]);
	}
	let page = login.build().await.map_err(|error| describe_no_page(error, events))?;
	let answer = visit.open(page.url.as_str()).await?;

	client.oauth().finish_login(answer).await.map_err(|error| describe_web_error(&error, events))
}

/// Does the same on the page of the service that a server without passwords leaves the sign in to
async fn sign_in_with_sso(client: &Client, events: &EventSink) -> Result<(), String> {
	let visit = Visit::prepare(events).await?;
	let auth = client.matrix_auth();
	let page = auth
		.get_sso_login_url(visit.redirect.as_str(), None)
		.await
		.map_err(|error| describe_no_page(error, events))?;
	let answer = visit.open(&page).await?;
	let login = auth.login_with_sso_callback(answer).map_err(|error| events.plain(gettext(UNFINISHED), error))?;

	login
		.initial_device_display_name(App::NAME)
		.send()
		.await
		.map(drop)
		.map_err(|error| describe_error(&error, events))
}

/// Signs in with a new store in the folder, or tells why not
pub async fn sign_in(store: &Path, passphrase: &str, server: &str, way: Way, events: &EventSink) -> Result<Client, String> {
	let builder = client_builder(store, passphrase)
		.await
		.map_err(|error| events.plain(gettext("The account could not be prepared.\nTry again."), error))?;
	let client = hurry(server, find_server(builder, server, events)).await?;

	match way {
		Way::Password { user, password } => sign_in_with_password(&client, server, &user, &password, events).await?,
		Way::Web { create } => match hurry(server, find_kind(&client, server)).await? {
			ServerKind::Sso => sign_in_with_sso(&client, events).await?,
			_ => sign_in_on_web(&client, create, events).await?,
		},
	}
	Ok(client)
}
