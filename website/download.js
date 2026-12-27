// Lets the buttons start the download of the newest app. Without an answer they open the page of the newest release
const LATEST_RELEASE = "https://api.github.com/repos/Crimson-Org/crimson-chat/releases/latest";

try {
	const response = await fetch(LATEST_RELEASE);
	if (!response.ok)
		throw new Error(`GitHub answered ${response.status}`);
	const release = await response.json();
	const app = release.assets.find(asset => asset.name.endsWith(".AppImage"));
	document.querySelectorAll(".download").forEach(button => {
		button.href = app.browser_download_url;
	});
} catch (error) {
	console.error(error.message);
}
