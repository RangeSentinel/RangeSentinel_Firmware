import * as query from "/modules/query.js";

const REFRESH_MS = 5000;
const MAX_NAME_LENGTH = 19; // NodeRecord::nodeName is char[20]

const cards = document.querySelector("#node-cards");
const notifications = document.querySelector("#notification-dropdown");
const badge = document.querySelector("#notif-count");
const devSwitch = document.querySelector("#dev-switch");
const wifiHelp = document.querySelector("#wifi-help");

let editing = false; // pause refreshes while a name is being edited

const escapeHtml = (text) => String(text).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);

function renderCard(node, devView) {
    const battery = node.sensors.find((s) => s.type === "battery");
    const door = node.sensors.find((s) => s.type === "door");

    let icon = "";
    let status = "";
    let statusClass = "text-dark";
    let lastSeen = "";

    if (node.type === "viewing") {
        icon = "viewing_node.svg";
        status = "Viewer";
    } else {
        if (door) {
            const open = door.value === "Open";
            icon = open ? "door_open.svg" : "door_front.svg";
            status = door.value;
            if (open) statusClass = "text-danger";
        }
        lastSeen = node.timeAgo == null
            ? "Not seen since restart"
            : `${Math.floor(node.timeAgo / 1000)} seconds ago`;
    }

    const batteryIcon = battery && battery.value < 20 ? "battery_empty.svg" : "battery_frame_full.svg";

    return `
    <div class="col-6 col-md-4 justify-content-center d-flex">
        <div id="${node.id}" class="card w-100 text-center ${node.alert ? "bg-warning" : "bg-light"}">
            <div class="card-header">
                <h5 class="float-start card-title">${escapeHtml(node.name)}</h5>
                <button class="btn btn-link edit-name" type="button"><img class="w-50 h-50 img-fluid float-end ms-3" src="/img/edit.svg" alt="Edit Device Name"></button>
                <button class="alert-clear btn btn-sm float-end" style="background-color: #4a4a4a; border: none; color: white;">Clear</button>
            </div>
            <div class="card-body">
                ${icon ? `<img width="40em" src="/img/${icon}" alt="Sensor Icon">` : ""}
                <hr class="mb-4">
                <h3 class="${statusClass}">${status}</h3>
            </div>
            <div class="card-footer text-muted d-flex align-items-center">
                <span>
                    <img src="/img/${batteryIcon}" alt="Battery Level:">
                    <em class="ms-1">${battery ? `${battery.value}%` : ""}</em>
                </span>
                <em class="last-seen ms-3">${lastSeen}</em>
            </div>
            ${devView ? `
            <div class="card-footer">
                <h5>Node ID: ${node.id}</h5>
                <h5>MAC: ${node.mac}</h5>
            </div>` : ""}
        </div>
    </div>`;
}

function renderNotification(alert) {
    return `<li><a class="dropdown-item" data-node-id="${alert.id}" href="#${alert.id}">${escapeHtml(alert.name)}: ${alert.reasons.join(", ")}</a></li>`;
}

function setNotificationCount(count) {
    badge.textContent = count;
    badge.style.display = count > 0 ? "inline-block" : "none";
}

async function refresh() {
    if (editing) return;
    const [nodes, alerts] = await Promise.all([query.getNodes(), query.getAlerts()]);
    if (editing) return; // an edit may have started while we were waiting

    if (nodes) {
        cards.innerHTML = nodes.map((node) => renderCard(node, devSwitch.checked)).join("");
    }
    if (alerts) {
        notifications.innerHTML = alerts.map(renderNotification).join("");
        setNotificationCount(alerts.length);
    }
}

async function clearAlert(card) {
    const result = await query.acknowledgeAlert(card.id);
    if (!result.ok) {
        console.error(result.text);
        return;
    }
    card.classList.replace("bg-warning", "bg-light");
    notifications.querySelector(`[data-node-id="${card.id}"]`)?.closest("li").remove();
    setNotificationCount(notifications.children.length);
}

function startRename(card) {
    const title = card.querySelector(".card-title");
    if (title.querySelector("input")) return;

    editing = true;
    const original = title.textContent;
    const input = document.createElement("input");
    input.className = "form-control form-control-sm";
    input.maxLength = MAX_NAME_LENGTH;
    input.value = original;
    title.replaceChildren(input);
    input.focus();

    input.addEventListener("keydown", (event) => {
        if (event.key === "Enter") input.blur();
    });
    input.addEventListener("focusout", async () => {
        const name = input.value.trim();
        title.textContent = name || original;
        if (name && name !== original) {
            const result = await query.renameNode(card.id, name);
            if (!result.ok) {
                title.textContent = original;
                console.error(result.text);
            }
        }
        editing = false;
    }, { once: true });
}

document.addEventListener("click", (event) => {
    const clearButton = event.target.closest(".alert-clear");
    if (clearButton) clearAlert(clearButton.closest(".card"));

    const editButton = event.target.closest(".edit-name");
    if (editButton) startRename(editButton.closest(".card"));
});

document.querySelector("#wifi-button").addEventListener("click", async () => {
    const password = document.querySelector("#wifi-password").value.trim();
    if (password.length < 8 || password.length > 63) {
        wifiHelp.textContent = "Password must be 8 to 63 characters";
        return;
    }
    const result = await query.setWifiPassword(password);
    wifiHelp.textContent = result.ok
        ? "Password saved. Reconnect to the network using the new password."
        : result.text;
});

devSwitch.addEventListener("change", refresh);

refresh();
setInterval(refresh, REFRESH_MS);
