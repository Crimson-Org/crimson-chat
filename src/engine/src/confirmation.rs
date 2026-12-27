//! Changes to the account that the server only makes once the user confirms them, with the password or on the server's page

use std::{borrow::Cow, time::Duration};

use matrix_sdk::{
	Client, Error, HttpError,
	ruma::api::{
		OutgoingRequestExt,
		auth_scheme::SendAccessToken,
		client::uiaa::{AuthData, AuthType, Password, UiaaInfo, UserIdentifier, get_uiaa_fallback_page},
	},
};
use serde_json::json;

use crate::{events::EventSink, patience::Patience, sign_in::{ServerKind, find_login_kind}};

/// Tells the app in an "account" event whether the user does so on a page, since the server takes no password from the app
pub async fn describe(client: Client, events: EventSink) {
	let mut patience = Patience::new();
	let is_on_page = client.oauth().full_session().is_some() || loop {
		if let Some(kind) = find_login_kind(&client).await {
			break matches!(kind, ServerKind::Sso);
		}
		patience.wait().await;
	};

	events.send(json!({"event": "account", "confirms-on-page": is_on_page}));
}

async fn find_page(client: &Client, session: &str) -> matrix_sdk::Result<String> {
	let versions = client.supported_versions().await?;
	let request = get_uiaa_fallback_page::v3::Request::new(AuthType::Sso, session.to_owned())
		.try_into_http_request::<Vec<u8>>(client.homeserver().as_str(), SendAccessToken::None, Cow::Owned(versions))
		.map_err(HttpError::IntoHttp)?;

	Ok(request.uri().to_string())
}

/// Answers a server that turned a first request down to ask who makes it. Without a password that the server takes, its
/// page opens in the browser, and the answer then counts once the user was there
pub async fn answer(client: &Client, asked: &UiaaInfo, password: String, events: &EventSink) -> matrix_sdk::Result<AuthData> {
	let user = client.user_id().ok_or(Error::AuthenticationRequired)?;
	let takes = |stage: AuthType| asked.flows.iter().any(|flow| flow.stages == [stage.clone()]);
	let has_password = !password.is_empty() && takes(AuthType::Password);

	if let (Some(session), true, false) = (&asked.session, takes(AuthType::Sso), has_password) {
		events.send(json!({"event": "account-page", "uri": find_page(client, session).await?}));
		return Ok(AuthData::fallback_acknowledgement(session.clone()));
	}
	let mut answer = Password::new(UserIdentifier::Matrix(user.to_owned().into()), password);
	answer.session = asked.session.clone();
	Ok(AuthData::Password(answer))
}

/// Makes the request, and again with what confirms it, which waits for the user while they are on the page
pub async fn confirm<T, E: Into<Error>, Asked: Future<Output = Result<T, E>>>(client: &Client, password: String,
	events: &EventSink, request: impl Fn(Option<AuthData>) -> Asked) -> matrix_sdk::Result<T> {
	const LONGEST_WAIT: Duration = Duration::from_mins(2);
	const PAUSE: Duration = Duration::from_secs(1);
	let refusal = match request(None).await {
		Err(refusal) => refusal.into(),
		Ok(done) => return Ok(done),
	};
	let Some(asked) = refusal.as_uiaa_response() else { return Err(refusal) };
	let answer = answer(client, asked, password, events).await?;
	if !matches!(answer, AuthData::FallbackAcknowledgement(_)) {
		return request(Some(answer)).await.map_err(Into::into);
	}
	let wait = async {
		loop {
			match request(Some(answer.clone())).await.map_err(Into::into) {
				Err(error) if error.as_uiaa_response().is_some_and(|asked| asked.auth_error.is_none()) => {
					tokio::time::sleep(PAUSE).await;
				}
				result => return result,
			}
		}
	};

	tokio::time::timeout(LONGEST_WAIT, wait).await.unwrap_or(Err(Error::Timeout))
}
