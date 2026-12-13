// REST helpers shared by the tabs. During `npm start` the dev server proxies the API to the board
// (see webpack.config.js). 401 (login required) and 403 {setup: true} (no password set, request
// not from the access point) raise an "auth-required" window event; app() then shows the login.
export const api = (path, options) =>
  fetch(path, options).then(async (res) => {
    const body = await res.json().catch(() => ({}));
    if (res.status === 401 || (res.status === 403 && body.setup)) window.dispatchEvent(new CustomEvent("auth-required"));
    if (!res.ok) throw new Error(body.error || `${res.status} ${res.statusText}`);
    return body;
  });

export const post = (path, body) =>
  api(path, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: body === undefined ? undefined : JSON.stringify(body),
  });
