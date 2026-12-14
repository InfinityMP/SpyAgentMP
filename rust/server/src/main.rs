//! The GoldenEyeXBLAMP server, `server` (`server.exe` on Windows): the shared NPLN server program (`npln/rust/server`, which
//! says what its commands are) as GoldenEyeXBLAMP, with the game's rules, and System Link's rooms and signalling
//! (`gexblamp-syslink`) beside the seat API:
//!
//!   server seat [server.toml]      the seat API, and the rooms on the next port (GEXBLAMP_SYSLINK_BIND)
//!   server syslink [server.toml]   the rooms alone

#[tokio::main]
async fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let cmd = args.first().map(String::as_str);
    let cfg = args.get(1).cloned().unwrap_or_else(|| "config/server.toml".into());
    if matches!(cmd, Some("seat") | Some("server") | Some("syslink")) {
        product::install(gexblamp_rules::PRODUCT);
        let opts = match gexblamp_syslink::Options::from_config(&cfg) {
            Ok(o) => o,
            Err(e) => {
                eprintln!("server: syslink: {cfg}: {e}");
                std::process::exit(1);
            }
        };
        if cmd == Some("syslink") {
            if let Err(e) = gexblamp_syslink::serve(opts).await {
                eprintln!("server: syslink: {e}");
                std::process::exit(1);
            }
            return;
        }
        tokio::spawn(async move {
            if let Err(e) = gexblamp_syslink::serve(opts).await {
                eprintln!("server: syslink: {e}");
                std::process::exit(1);
            }
        });
    }
    npln_server::run(gexblamp_rules::PRODUCT, std::sync::Arc::new(gexblamp_rules::Rules)).await
}
