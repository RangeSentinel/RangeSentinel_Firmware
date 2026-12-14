// HTTP helpers for the viewing node's /web API.
// URLs are relative so the page works under any host name the node is reached by.

function withParams(path, params) {
  const query = Object.entries(params)
    .map(([key, value]) => `${encodeURIComponent(key)}=${encodeURIComponent(value)}`)
    .join("&");
  return query ? `${path}?${query}` : path;
}

// Returns the parsed JSON body, or null if the request failed.
async function getJson(path) {
  try {
    const response = await fetch(path);
    if (response.ok) return await response.json();
    console.error(`${path}: HTTP ${response.status}`);
  } catch (error) {
    console.error(`${path}: ${error.message}`);
  }
  return null;
}

// Returns { ok, text } so callers can show the server's error message.
async function post(path, params) {
  try {
    const response = await fetch(withParams(path, params), { method: "POST" });
    return { ok: response.ok, text: await response.text() };
  } catch (error) {
    return { ok: false, text: "Could not reach the viewing node" };
  }
}

export const getNodes = () => getJson("/web/nodes");
export const getAlerts = () => getJson("/web/alerts");
export const acknowledgeAlert = (id) => post("/web/ack", { id });
export const renameNode = (id, name) => post("/web/rename", { id, name });
export const setWifiPassword = (password) => post("/web/wifi-password", { password });
