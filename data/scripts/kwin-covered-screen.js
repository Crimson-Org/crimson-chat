// Runs in KWin, and tells Crimson Chat the name of the screen that the window in use covers all of, or "" for none

let followed = null;
let told = null;


function findCoveredScreen() {
	// Sizes in pixels are not whole numbers on a screen with a scale such as 1.25
	const ROUNDING = 1;
	if (!followed || followed.specialWindow)
		return "";
	const window = followed.frameGeometry, screen = followed.output.geometry;
	const isCovered = window.x <= screen.x + ROUNDING && window.y <= screen.y + ROUNDING
		&& window.x + window.width >= screen.x + screen.width - ROUNDING
		&& window.y + window.height >= screen.y + screen.height - ROUNDING;
	return isCovered ? followed.output.name : "";
}


function tell() {
	const name = findCoveredScreen();
	if (name === told)
		return;
	told = name;
	callDBus("io.github.CrimsonOrg.CrimsonChat", "/CoveredScreen", "io.github.CrimsonOrg.CrimsonChat.CoveredScreen", "Tell", name);
}


function follow(window) {
	if (followed)
		followed.frameGeometryChanged.disconnect(tell);
	followed = window;
	if (followed)
		followed.frameGeometryChanged.connect(tell);
	tell();
}


workspace.windowActivated.connect(follow);
follow(workspace.activeWindow);
