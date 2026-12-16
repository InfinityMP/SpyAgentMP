//! System Link over the internet: the rooms players meet in, and the signalling their ICE connections need.
//!
//! GoldenEye's System Link is a LAN game: a search is a broadcast, a match is a full mesh of UDP packets between the
//! players' addresses. The mod (native/src/syslink.c) carries it over the internet by making each **room** a virtual
//! LAN: every member of a room has a slot (1-4), the mod gives the game a virtual address per slot, and between each
//! pair of members it opens a direct ICE connection (libjuice), through the server's TURN relay when the routers
//! between them allow nothing direct. This service is the meeting point only: it never carries game traffic.
//!
//! HTTP, JSON, every call with the player's seat ticket (`Authorization: Bearer <ticket>`): the ticket's name is the
//! player. Under `/syslink/v1`:
//!
//! | Call | What |
//! | --- | --- |
//! | `GET rooms` | the open rooms, the player's own, and the TURN relay to use |
//! | `POST rooms` | a new room, with the player in slot 1 (leaving any other) |
//! | `POST rooms/{id}/join` | a slot in a room (leaving any other) |
//! | `POST leave` | out of the room |
//! | `POST signal` `{to, data}` | an ICE message for another member of the room |
//! | `GET events?wait=S` | what happened in the room since the last call, waiting up to S s (at most 25) for something |
//!
//! A member that has not asked for events for [`MEMBER_TIMEOUT`] is out; an empty room is gone. Everything is in memory:
//! a restart empties the rooms, and the mods join again.
//!
//! Hardening (the VM is shared): bodies are at most [`BODY_MAX`] bytes, a signal's data at most [`SIGNAL_MAX`], every
//! call is counted against its address ([`RATE_PER_SEC`]) before anything is decoded, and the ticket is checked before
//! the body is read. Behind a proxy on the same machine the address is the proxy's `CF-Connecting-IP`; from anyone
//! else that header is ignored.

use std::collections::{HashMap, VecDeque};
use std::net::{IpAddr, SocketAddr};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use axum::extract::{ConnectInfo, DefaultBodyLimit, Path, Query, State};
use axum::http::{HeaderMap, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::routing::{get, post};
use axum::{Json, Router};
use serde::Deserialize;
use serde_json::{json, Value};
use tokio::sync::Notify;

/// Members of a room: GoldenEye's System Link plays four.
pub const ROOM_SLOTS: usize = 4;
/// Rooms at once; a new one past this is refused.
pub const ROOMS_MAX: usize = 512;
/// A member that asked for nothing this long is out of its room.
pub const MEMBER_TIMEOUT: Duration = Duration::from_secs(30);
/// Longest wait of an events call.
pub const WAIT_MAX: u64 = 25;
/// Largest request body.
pub const BODY_MAX: usize = 8 * 1024;
/// Largest signal (an ICE description or candidate).
pub const SIGNAL_MAX: usize = 4096;
/// Events kept for a member that does not collect them; older ones go first.
pub const INBOX_MAX: usize = 256;
/// Events in one answer (the rest come with the next call), so an answer stays under about 140 KB.
pub const EVENTS_PER_CALL: usize = 32;
/// Calls per second per address, and the burst allowed.
pub const RATE_PER_SEC: f64 = 20.0;
pub const RATE_BURST: f64 = 60.0;

/// The TURN relay the mods use when nothing direct gets through (the lobby's, `[lobby] turn_port`).
#[derive(Clone, Debug)]
pub struct Turn {
    pub host: String,
    pub port: u16,
    pub username: String,
    pub password: String,
}

pub struct Options {
    pub bind: SocketAddr,
    pub tickets: ticket::TicketVerifier,
    pub turn: Option<Turn>,
}

impl Options {
    /// From the server's own `server.toml`: its ticket keys, its TURN relay, and where to listen: `<PREFIX>_SYSLINK_BIND`,
    /// else the seat API's address with the next port (7000 -> 7001). The TURN credentials are the lobby's
    /// (the product's id).
    pub fn from_config(path: &str) -> Result<Self, Box<dyn std::error::Error>> {
        let cfg = config::ServerConfig::load(path)?;
        let tickets = ticket::TicketVerifier::from_entries(&cfg.ticket.public_keys)
            .map_err(|e| format!("[ticket] public_keys: {e}"))?;
        let env = format!("{}_SYSLINK_BIND", product::get().env_prefix);
        let bind: SocketAddr = match std::env::var(&env) {
            Ok(v) if !v.is_empty() => v.parse().map_err(|_| format!("{env}: not an address:port"))?,
            _ => {
                let mut seat: SocketAddr = cfg.seats.bind.parse().map_err(|_| "[seats] bind: not an address:port")?;
                seat.set_port(seat.port().checked_add(1).ok_or("[seats] bind: no port after it")?);
                seat
            }
        };
        let turn = (cfg.lobby.turn_port != 0).then(|| Turn {
            host: cfg.lobby.public_host.clone(),
            port: cfg.lobby.turn_port,
            username: product::get().id.to_string(),
            password: product::get().id.to_string(),
        });
        Ok(Self { bind, tickets, turn })
    }
}

// ---- state

struct Member {
    name: String,
    seen: Instant,
    inbox: VecDeque<Value>,
    notify: Arc<Notify>,
}

struct Room {
    host: String,
    created: u64,
    slots: [Option<Member>; ROOM_SLOTS],
}

impl Room {
    fn members(&self) -> Value {
        Value::Array(
            self.slots
                .iter()
                .enumerate()
                .filter_map(|(i, m)| m.as_ref().map(|m| json!({"slot": i + 1, "name": m.name})))
                .collect(),
        )
    }
    fn count(&self) -> usize {
        self.slots.iter().filter(|m| m.is_some()).count()
    }
    /// An event for every member but `except` (a slot, 1-based; 0 none).
    fn tell(&mut self, except: usize, ev: Value) {
        for (i, m) in self.slots.iter_mut().enumerate() {
            if let Some(m) = m.as_mut().filter(|_| i + 1 != except) {
                push(m, ev.clone());
            }
        }
    }
}

fn push(m: &mut Member, ev: Value) {
    if m.inbox.len() >= INBOX_MAX {
        m.inbox.pop_front();
    }
    m.inbox.push_back(ev);
    m.notify.notify_one();
}

#[derive(Default)]
struct Rooms {
    rooms: HashMap<u32, Room>,
    /// Each player's room and slot (1-based).
    by_name: HashMap<String, (u32, usize)>,
}

impl Rooms {
    fn leave(&mut self, name: &str) {
        let Some((id, slot)) = self.by_name.remove(name) else { return };
        let Some(room) = self.rooms.get_mut(&id) else { return };
        // its own events call, if one waits, ends now (and finds it out of the room)
        if let Some(m) = room.slots[slot - 1].take() {
            m.notify.notify_one();
        }
        room.tell(slot, json!({"type": "left", "slot": slot}));
        if room.count() == 0 {
            self.rooms.remove(&id);
        }
    }

    /// A slot in room id, out of any other room once it is sure there is one.
    fn enter(&mut self, id: u32, name: &str) -> Result<usize, ApiError> {
        let room = self.rooms.get(&id).ok_or(ApiError::new(StatusCode::NOT_FOUND, "ROOM_NOT_FOUND", "no such room"))?;
        if room.count() >= ROOM_SLOTS {
            return Err(ApiError::new(StatusCode::CONFLICT, "ROOM_FULL", "the room is full"));
        }
        self.leave(name);
        let room = self.rooms.get_mut(&id).ok_or(ApiError::new(StatusCode::NOT_FOUND, "ROOM_NOT_FOUND", "no such room"))?;
        let free = room.slots.iter().position(|m| m.is_none()).ok_or(ApiError::new(StatusCode::CONFLICT, "ROOM_FULL", "the room is full"))?;
        let slot = free + 1;
        room.slots[free] = Some(Member { name: name.to_string(), seen: Instant::now(), inbox: VecDeque::new(), notify: Arc::new(Notify::new()) });
        room.tell(slot, json!({"type": "joined", "slot": slot, "name": name}));
        self.by_name.insert(name.to_string(), (id, slot));
        Ok(slot)
    }

    fn view(&self, name: &str) -> Value {
        match self.by_name.get(name).and_then(|(id, slot)| self.rooms.get(id).map(|r| (id, slot, r))) {
            Some((id, slot, r)) => json!({"room": id, "slot": slot, "host": r.host, "members": r.members()}),
            None => Value::Null,
        }
    }

    /// Members silent for MEMBER_TIMEOUT are out; empty rooms are gone.
    fn sweep(&mut self, now: Instant) -> usize {
        let gone: Vec<String> = self
            .rooms
            .values()
            .flat_map(|r| r.slots.iter().flatten())
            .filter(|m| now.duration_since(m.seen) > MEMBER_TIMEOUT)
            .map(|m| m.name.clone())
            .collect();
        for name in &gone {
            self.leave(name);
        }
        gone.len()
    }
}

struct Limiter {
    buckets: HashMap<IpAddr, (f64, Instant)>,
}

impl Limiter {
    fn allow(&mut self, ip: IpAddr, now: Instant) -> bool {
        if self.buckets.len() > 10_000 {
            self.buckets.retain(|_, (_, t)| now.duration_since(*t) < Duration::from_secs(60));
        }
        let (tokens, last) = self.buckets.entry(ip).or_insert((RATE_BURST, now));
        *tokens = (*tokens + now.duration_since(*last).as_secs_f64() * RATE_PER_SEC).min(RATE_BURST);
        *last = now;
        if *tokens < 1.0 {
            return false;
        }
        *tokens -= 1.0;
        true
    }
}

struct Shared {
    rooms: Mutex<Rooms>,
    limiter: Mutex<Limiter>,
    tickets: ticket::TicketVerifier,
    turn: Option<Turn>,
}

// ---- errors

#[derive(Debug)]
pub struct ApiError {
    status: StatusCode,
    code: &'static str,
    message: &'static str,
}

impl ApiError {
    const fn new(status: StatusCode, code: &'static str, message: &'static str) -> Self {
        Self { status, code, message }
    }
}

impl IntoResponse for ApiError {
    fn into_response(self) -> Response {
        (self.status, Json(json!({"error": {"code": self.code, "message": self.message}}))).into_response()
    }
}

/// The client's address, as the seat API takes it: a proxy on this machine (the only loopback peer) says it in
/// CF-Connecting-IP; a direct call is its TCP peer, whatever it claims.
fn client_ip(peer: SocketAddr, headers: &HeaderMap) -> IpAddr {
    let peer = peer.ip().to_canonical();
    if !peer.is_loopback() {
        return peer;
    }
    let said = headers.get("cf-connecting-ip").and_then(|v| v.to_str().ok()).and_then(|v| v.trim().parse::<IpAddr>().ok());
    said.map_or(peer, |ip| ip.to_canonical())
}

/// The calling player's name, after the address's rate and the ticket's signature.
fn caller(s: &Shared, peer: SocketAddr, headers: &HeaderMap) -> Result<String, ApiError> {
    if !s.limiter.lock().unwrap().allow(client_ip(peer, headers), Instant::now()) {
        return Err(ApiError::new(StatusCode::TOO_MANY_REQUESTS, "RATE_LIMITED", "too many calls: slow down"));
    }
    let unauth = ApiError::new(StatusCode::UNAUTHORIZED, "TICKET_INVALID", "a seat ticket is needed");
    let auth = headers.get("authorization").and_then(|v| v.to_str().ok()).ok_or(unauth)?;
    let t = auth.strip_prefix("Bearer ").ok_or(ApiError::new(StatusCode::UNAUTHORIZED, "TICKET_INVALID", "a seat ticket is needed"))?;
    let now = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let claims = s
        .tickets
        .verify(t.trim(), now)
        .map_err(|_| ApiError::new(StatusCode::UNAUTHORIZED, "TICKET_INVALID", "the seat ticket was refused"))?;
    Ok(claims.name)
}

type Ctx = (State<Arc<Shared>>, ConnectInfo<SocketAddr>, HeaderMap);

fn turn_json(t: &Option<Turn>) -> Value {
    match t {
        Some(t) => json!({"host": t.host, "port": t.port, "username": t.username, "password": t.password}),
        None => Value::Null,
    }
}

async fn list((State(s), ConnectInfo(a), h): Ctx) -> Result<Json<Value>, ApiError> {
    let name = caller(&s, a, &h)?;
    let rooms = s.rooms.lock().unwrap();
    let mut list: Vec<(u64, Value)> = rooms
        .rooms
        .iter()
        .filter(|(_, r)| r.count() < ROOM_SLOTS)
        .map(|(id, r)| {
            let players: Vec<&str> = r.slots.iter().flatten().map(|m| m.name.as_str()).collect();
            (r.created, json!({"id": id, "host": r.host, "players": players, "max": ROOM_SLOTS}))
        })
        .collect();
    list.sort_by_key(|(created, _)| std::cmp::Reverse(*created));
    let list: Vec<Value> = list.into_iter().take(50).map(|(_, v)| v).collect();
    Ok(Json(json!({"rooms": list, "you": rooms.view(&name), "turn": turn_json(&s.turn)})))
}

async fn create((State(s), ConnectInfo(a), h): Ctx) -> Result<Json<Value>, ApiError> {
    let name = caller(&s, a, &h)?;
    let mut rooms = s.rooms.lock().unwrap();
    rooms.leave(&name);
    if rooms.rooms.len() >= ROOMS_MAX {
        return Err(ApiError::new(StatusCode::SERVICE_UNAVAILABLE, "ROOMS_FULL", "no more rooms on this server now"));
    }
    let mut id = rand::random::<u32>() & 0x7FFF_FFFF;
    while id == 0 || rooms.rooms.contains_key(&id) {
        id = rand::random::<u32>() & 0x7FFF_FFFF;
    }
    let created = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    rooms.rooms.insert(id, Room { host: name.clone(), created, slots: Default::default() });
    rooms.enter(id, &name)?;
    Ok(Json(rooms.view(&name)))
}

async fn join(Path(id): Path<u32>, (State(s), ConnectInfo(a), h): Ctx) -> Result<Json<Value>, ApiError> {
    let name = caller(&s, a, &h)?;
    let mut rooms = s.rooms.lock().unwrap();
    if rooms.by_name.get(&name).map(|(r, _)| *r) != Some(id) {
        rooms.enter(id, &name)?;
    }
    Ok(Json(rooms.view(&name)))
}

async fn leave((State(s), ConnectInfo(a), h): Ctx) -> Result<StatusCode, ApiError> {
    let name = caller(&s, a, &h)?;
    s.rooms.lock().unwrap().leave(&name);
    Ok(StatusCode::NO_CONTENT)
}

#[derive(Deserialize)]
struct Signal {
    to: usize,
    data: String,
}

async fn signal((State(s), ConnectInfo(a), h): Ctx, body: axum::body::Bytes) -> Result<StatusCode, ApiError> {
    let name = caller(&s, a, &h)?;   // before the body is decoded
    let sig: Signal = serde_json::from_slice(&body).map_err(|_| ApiError::new(StatusCode::BAD_REQUEST, "BAD_REQUEST", "expected {to, data}"))?;
    if sig.data.len() > SIGNAL_MAX {
        return Err(ApiError::new(StatusCode::PAYLOAD_TOO_LARGE, "TOO_LARGE", "the signal is too large"));
    }
    let mut rooms = s.rooms.lock().unwrap();
    let not_in = ApiError::new(StatusCode::CONFLICT, "NOT_IN_ROOM", "not in a room");
    let (id, from) = *rooms.by_name.get(&name).ok_or(not_in)?;
    let room = rooms.rooms.get_mut(&id).ok_or(ApiError::new(StatusCode::CONFLICT, "NOT_IN_ROOM", "not in a room"))?;
    if let Some(m) = room.slots[from - 1].as_mut() {
        m.seen = Instant::now();
    }
    let target = sig
        .to
        .checked_sub(1)
        .and_then(|i| room.slots.get_mut(i))
        .and_then(|m| m.as_mut())
        .filter(|_| sig.to != from)
        .ok_or(ApiError::new(StatusCode::NOT_FOUND, "NO_SUCH_MEMBER", "nobody in that slot"))?;
    push(target, json!({"type": "signal", "from": from, "data": sig.data}));
    Ok(StatusCode::NO_CONTENT)
}

#[derive(Deserialize)]
struct Wait {
    #[serde(default)]
    wait: u64,
}

async fn events(Query(q): Query<Wait>, (State(s), ConnectInfo(a), h): Ctx) -> Result<Json<Value>, ApiError> {
    let name = caller(&s, a, &h)?;
    let deadline = Instant::now() + Duration::from_secs(q.wait.min(WAIT_MAX));
    loop {
        let notify = {
            let mut rooms = s.rooms.lock().unwrap();
            let (id, slot) = *rooms.by_name.get(&name).ok_or(ApiError::new(StatusCode::CONFLICT, "NOT_IN_ROOM", "not in a room"))?;
            let room = rooms.rooms.get_mut(&id).ok_or(ApiError::new(StatusCode::CONFLICT, "NOT_IN_ROOM", "not in a room"))?;
            let members = room.members();
            let m = room.slots[slot - 1].as_mut().ok_or(ApiError::new(StatusCode::CONFLICT, "NOT_IN_ROOM", "not in a room"))?;
            m.seen = Instant::now();
            if !m.inbox.is_empty() || Instant::now() >= deadline {
                let n = m.inbox.len().min(EVENTS_PER_CALL);
                let evs: Vec<Value> = m.inbox.drain(..n).collect();
                return Ok(Json(json!({"room": id, "slot": slot, "members": members, "events": evs})));
            }
            m.notify.clone()
        };
        let left = deadline.saturating_duration_since(Instant::now());
        let _ = tokio::time::timeout(left, notify.notified()).await;
    }
}

/// The service's routes (for the tests: [`serve`] runs them).
pub fn router(opts: &Options) -> Router {
    build(opts).0
}

fn build(opts: &Options) -> (Router, Arc<Shared>) {
    let shared = Arc::new(Shared {
        rooms: Mutex::new(Rooms::default()),
        limiter: Mutex::new(Limiter { buckets: HashMap::new() }),
        tickets: opts.tickets.clone(),
        turn: opts.turn.clone(),
    });
    let app = Router::new()
        .route("/syslink/v1/rooms", get(list).post(create))
        .route("/syslink/v1/rooms/:id/join", post(join))
        .route("/syslink/v1/leave", post(leave))
        .route("/syslink/v1/signal", post(signal))
        .route("/syslink/v1/events", get(events))
        .layer(DefaultBodyLimit::max(BODY_MAX))
        .with_state(shared.clone());
    (app, shared)
}

/// Serves until the process ends, sweeping silent members every 5 s.
pub async fn serve(opts: Options) -> std::io::Result<()> {
    let (app, shared) = build(&opts);
    let listener = tokio::net::TcpListener::bind(opts.bind).await?;
    eprintln!(
        "syslink: rooms and signalling on http://{} (TURN {})",
        listener.local_addr()?,
        opts.turn.as_ref().map(|t| format!("{}:{}", t.host, t.port)).unwrap_or_else(|| "off".into())
    );
    let sweeper = shared.clone();
    tokio::spawn(async move {
        loop {
            tokio::time::sleep(Duration::from_secs(5)).await;
            let n = sweeper.rooms.lock().unwrap().sweep(Instant::now());
            if n > 0 {
                eprintln!("syslink: {n} silent member(s) left their rooms");
            }
        }
    });
    axum::serve(listener, app.into_make_service_with_connect_info::<SocketAddr>()).await
}
