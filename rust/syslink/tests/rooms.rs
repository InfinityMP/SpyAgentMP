//! The rooms service end to end through its router: tickets, rooms, signals, events, limits.

use std::net::SocketAddr;

use axum::body::Body;
use axum::extract::connect_info::MockConnectInfo;
use axum::http::{Request, StatusCode};
use axum::Router;
use http_body_util::BodyExt;
use serde_json::{json, Value};
use tower::ServiceExt;

struct T {
    app: Router,
    issuer: ticket::Issuer,
}

fn setup() -> T {
    setup_from([198, 51, 100, 1])
}

/// The service as a TCP peer at this address sees it.
fn setup_from(peer: [u8; 4]) -> T {
    let key = ticket::Issuer::generate();
    let issuer = ticket::Issuer::new("k1", key);
    let mut tickets = ticket::TicketVerifier::default();
    tickets.add("k1", &issuer.public_key_b64()).unwrap();
    let opts = spyagentmp_syslink::Options {
        bind: "127.0.0.1:0".parse().unwrap(),
        tickets,
        turn: Some(spyagentmp_syslink::Turn { host: "203.0.113.7".into(), port: 3480, username: "u".into(), password: "p".into() }),
    };
    let app = spyagentmp_syslink::router(&opts).layer(MockConnectInfo(SocketAddr::from((peer, 5000))));
    T { app, issuer }
}

impl T {
    fn ticket(&self, name: &str) -> String {
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_secs();
        self.issuer.sign(ticket::Claims { v: 1, iss: "test".into(), kid: String::new(), sid: format!("s-{name}"), name: name.into(), iat: now, exp: now + 600 })
    }

    async fn call(&self, who: Option<&str>, method: &str, uri: &str, body: Option<Value>) -> (StatusCode, Value) {
        let mut req = Request::builder().method(method).uri(uri);
        if let Some(w) = who {
            req = req.header("authorization", format!("Bearer {}", self.ticket(w)));
        }
        let req = match body {
            Some(b) => req.header("content-type", "application/json").body(Body::from(b.to_string())).unwrap(),
            None => req.body(Body::empty()).unwrap(),
        };
        let res = self.app.clone().oneshot(req).await.unwrap();
        let status = res.status();
        let bytes = res.into_body().collect().await.unwrap().to_bytes();
        (status, serde_json::from_slice(&bytes).unwrap_or(Value::Null))
    }
}

#[tokio::test]
async fn a_room_is_made_joined_signalled_and_left() {
    let t = setup();
    let (s, v) = t.call(Some("Bond"), "POST", "/syslink/v1/rooms", None).await;
    assert_eq!(s, StatusCode::OK);
    assert_eq!(v["slot"], 1);
    let id = v["room"].as_u64().unwrap();

    let (s, v) = t.call(Some("Natalya"), "GET", "/syslink/v1/rooms", None).await;
    assert_eq!(s, StatusCode::OK);
    assert_eq!(v["rooms"][0]["host"], "Bond");
    assert_eq!(v["turn"]["port"], 3480);
    assert!(v["you"].is_null());

    let (s, v) = t.call(Some("Natalya"), "POST", &format!("/syslink/v1/rooms/{id}/join"), None).await;
    assert_eq!(s, StatusCode::OK);
    assert_eq!(v["slot"], 2);
    assert_eq!(v["members"].as_array().unwrap().len(), 2);

    // Bond hears Natalya join, then her signal
    let (s, _) = t.call(Some("Natalya"), "POST", "/syslink/v1/signal", Some(json!({"to": 1, "data": "a=ice-ufrag:x"}))).await;
    assert_eq!(s, StatusCode::NO_CONTENT);
    let (_, v) = t.call(Some("Bond"), "GET", "/syslink/v1/events?wait=0", None).await;
    let evs = v["events"].as_array().unwrap();
    assert_eq!(evs[0], json!({"type": "joined", "slot": 2, "name": "Natalya"}));
    assert_eq!(evs[1], json!({"type": "signal", "from": 2, "data": "a=ice-ufrag:x"}));

    // nobody in slot 3; no signal to oneself
    let (s, _) = t.call(Some("Natalya"), "POST", "/syslink/v1/signal", Some(json!({"to": 3, "data": "x"}))).await;
    assert_eq!(s, StatusCode::NOT_FOUND);
    let (s, _) = t.call(Some("Natalya"), "POST", "/syslink/v1/signal", Some(json!({"to": 2, "data": "x"}))).await;
    assert_eq!(s, StatusCode::NOT_FOUND);

    // Bond leaves: Natalya hears it, and the room stays hers
    assert_eq!(t.call(Some("Bond"), "POST", "/syslink/v1/leave", None).await.0, StatusCode::NO_CONTENT);
    let (_, v) = t.call(Some("Natalya"), "GET", "/syslink/v1/events?wait=0", None).await;
    assert_eq!(v["events"][0], json!({"type": "left", "slot": 1}));
    assert_eq!(v["members"].as_array().unwrap().len(), 1);

    // the last one out: the room is gone
    t.call(Some("Natalya"), "POST", "/syslink/v1/leave", None).await;
    let (_, v) = t.call(Some("Bond"), "GET", "/syslink/v1/rooms", None).await;
    assert!(v["rooms"].as_array().unwrap().is_empty());
    let (s, _) = t.call(Some("Bond"), "POST", &format!("/syslink/v1/rooms/{id}/join"), None).await;
    assert_eq!(s, StatusCode::NOT_FOUND);
}

#[tokio::test]
async fn a_full_room_refuses_a_fifth() {
    let t = setup();
    let (_, v) = t.call(Some("P1"), "POST", "/syslink/v1/rooms", None).await;
    let id = v["room"].as_u64().unwrap();
    for p in ["P2", "P3", "P4"] {
        assert_eq!(t.call(Some(p), "POST", &format!("/syslink/v1/rooms/{id}/join"), None).await.0, StatusCode::OK);
    }
    let (s, v) = t.call(Some("P5"), "POST", &format!("/syslink/v1/rooms/{id}/join"), None).await;
    assert_eq!(s, StatusCode::CONFLICT);
    assert_eq!(v["error"]["code"], "ROOM_FULL");
    // a full room is not listed
    let (_, v) = t.call(Some("P5"), "GET", "/syslink/v1/rooms", None).await;
    assert!(v["rooms"].as_array().unwrap().is_empty());
}

#[tokio::test]
async fn no_ticket_no_service() {
    let t = setup();
    assert_eq!(t.call(None, "GET", "/syslink/v1/rooms", None).await.0, StatusCode::UNAUTHORIZED);
    let req = Request::builder().uri("/syslink/v1/rooms").header("authorization", "Bearer spy1.forged.sig").body(Body::empty()).unwrap();
    assert_eq!(t.app.clone().oneshot(req).await.unwrap().status(), StatusCode::UNAUTHORIZED);
    // a body is not read before the ticket is checked
    let (s, _) = t.call(None, "POST", "/syslink/v1/signal", Some(json!({"to": 1, "data": "x"}))).await;
    assert_eq!(s, StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn oversized_signals_are_refused() {
    let t = setup();
    let (_, v) = t.call(Some("A"), "POST", "/syslink/v1/rooms", None).await;
    let id = v["room"].as_u64().unwrap();
    t.call(Some("B"), "POST", &format!("/syslink/v1/rooms/{id}/join"), None).await;
    let big = "x".repeat(spyagentmp_syslink::SIGNAL_MAX + 1);
    let (s, _) = t.call(Some("B"), "POST", "/syslink/v1/signal", Some(json!({"to": 1, "data": big}))).await;
    assert_eq!(s, StatusCode::PAYLOAD_TOO_LARGE);
    let huge = "x".repeat(spyagentmp_syslink::BODY_MAX + 10);
    let (s, _) = t.call(Some("B"), "POST", "/syslink/v1/signal", Some(json!({"to": 1, "data": huge}))).await;
    assert_eq!(s, StatusCode::PAYLOAD_TOO_LARGE);
}

#[tokio::test]
async fn one_address_is_rate_limited() {
    let t = setup();
    // without a ticket: the address's rate is counted before the ticket is looked at
    let mut limited = false;
    for _ in 0..(spyagentmp_syslink::RATE_BURST as usize * 4) {
        if t.call(None, "GET", "/syslink/v1/rooms", None).await.0 == StatusCode::TOO_MANY_REQUESTS {
            limited = true;
            break;
        }
    }
    assert!(limited);
}

impl T {
    /// Uses up the rate of the address this CF-Connecting-IP names; whether the limit came.
    async fn drain(&self, cf: &str) -> bool {
        for _ in 0..(spyagentmp_syslink::RATE_BURST as usize * 4) {
            if self.status_from(cf).await == StatusCode::TOO_MANY_REQUESTS {
                return true;
            }
        }
        false
    }
    async fn status_from(&self, cf: &str) -> StatusCode {
        let req = Request::builder().uri("/syslink/v1/rooms").header("cf-connecting-ip", cf).body(Body::empty()).unwrap();
        self.app.clone().oneshot(req).await.unwrap().status()
    }
}

#[tokio::test]
async fn behind_the_local_proxy_each_player_has_their_own_rate() {
    let t = setup_from([127, 0, 0, 1]);
    assert!(t.drain("203.0.113.1").await);
    assert_eq!(t.status_from("203.0.113.2").await, StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn a_direct_caller_cannot_name_another_address() {
    let t = setup();
    assert!(t.drain("203.0.113.1").await);
    assert_eq!(t.status_from("203.0.113.2").await, StatusCode::TOO_MANY_REQUESTS);
}

#[tokio::test]
async fn a_full_room_keeps_a_joiner_in_their_own() {
    let t = setup();
    let (_, v) = t.call(Some("P1"), "POST", "/syslink/v1/rooms", None).await;
    let full = v["room"].as_u64().unwrap();
    for p in ["P2", "P3", "P4"] {
        t.call(Some(p), "POST", &format!("/syslink/v1/rooms/{full}/join"), None).await;
    }
    let (_, v) = t.call(Some("Q"), "POST", "/syslink/v1/rooms", None).await;
    let own = v["room"].as_u64().unwrap();
    assert_eq!(t.call(Some("Q"), "POST", &format!("/syslink/v1/rooms/{full}/join"), None).await.0, StatusCode::CONFLICT);
    let (_, v) = t.call(Some("Q"), "GET", "/syslink/v1/rooms", None).await;
    assert_eq!(v["you"]["room"].as_u64(), Some(own));
}

#[tokio::test]
async fn leaving_ends_ones_own_wait() {
    let t = setup();
    t.call(Some("A"), "POST", "/syslink/v1/rooms", None).await;
    let ticket = t.ticket("A");
    let app = t.app.clone();
    let waiter = tokio::spawn(async move {
        let req = Request::builder().uri("/syslink/v1/events?wait=10").header("authorization", format!("Bearer {ticket}")).body(Body::empty()).unwrap();
        let start = std::time::Instant::now();
        let status = app.oneshot(req).await.unwrap().status();
        (start.elapsed(), status)
    });
    tokio::time::sleep(std::time::Duration::from_millis(200)).await;
    t.call(Some("A"), "POST", "/syslink/v1/leave", None).await;
    let (took, status) = waiter.await.unwrap();
    assert!(took < std::time::Duration::from_secs(3), "{took:?}");
    assert_eq!(status, StatusCode::CONFLICT);
}

#[tokio::test]
async fn events_wait_for_something() {
    let t = setup();
    let (_, v) = t.call(Some("A"), "POST", "/syslink/v1/rooms", None).await;
    let id = v["room"].as_u64().unwrap();
    let waiter = {
        let t2 = T { app: t.app.clone(), issuer: ticket::Issuer::new("k1", ticket::Issuer::generate()) };
        let ticket = t.ticket("A");
        tokio::spawn(async move {
            let req = Request::builder().uri("/syslink/v1/events?wait=5").header("authorization", format!("Bearer {ticket}")).body(Body::empty()).unwrap();
            let start = std::time::Instant::now();
            let res = t2.app.oneshot(req).await.unwrap();
            let bytes = res.into_body().collect().await.unwrap().to_bytes();
            (start.elapsed(), serde_json::from_slice::<Value>(&bytes).unwrap())
        })
    };
    tokio::time::sleep(std::time::Duration::from_millis(200)).await;
    t.call(Some("B"), "POST", &format!("/syslink/v1/rooms/{id}/join"), None).await;
    let (took, v) = waiter.await.unwrap();
    assert!(took < std::time::Duration::from_secs(4), "the wait ended when B joined: {took:?}");
    assert_eq!(v["events"][0]["type"], "joined");
}
