//! The SpyAgentMP server, `server` (`server.exe` on Windows): the shared NPLN server program (`npln/rust/server`, which
//! says what its commands are) as SpyAgentMP, with the game's rules, and System Link's rooms and signalling
//! (`spyagentmp-syslink`) beside the seat API:
//!
//!   server seat [server.toml]      the seat API, and the rooms on the next port (SPYAGENTMP_SYSLINK_BIND)
//!   server syslink [server.toml]   the rooms alone

#[tokio::main]
async fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let cmd = args.first().map(String::as_str);
    let cfg = args.get(1).cloned().unwrap_or_else(|| "config/server.toml".into());
    // The rooms alone never reach npln_server::run, which prints the attribution for every other serving command.
    if cmd == Some("syslink") {
        eprintln!("{}\n{}", npln_server::ATTRIBUTION, npln_server::LICENSE_NOTICE);
    }
    if matches!(cmd, Some("seat") | Some("server") | Some("syslink")) {
        product::install(spyagentmp_rules::PRODUCT);
        let opts = match spyagentmp_syslink::Options::from_config(&cfg) {
            Ok(o) => o,
            Err(e) => {
                eprintln!("server: syslink: {cfg}: {e}");
                std::process::exit(1);
            }
        };
        if cmd == Some("syslink") {
            if let Err(e) = spyagentmp_syslink::serve(opts).await {
                eprintln!("server: syslink: {e}");
                std::process::exit(1);
            }
            return;
        }
        tokio::spawn(async move {
            if let Err(e) = spyagentmp_syslink::serve(opts).await {
                eprintln!("server: syslink: {e}");
                std::process::exit(1);
            }
        });
    }
    npln_server::run(spyagentmp_rules::PRODUCT, std::sync::Arc::new(spyagentmp_rules::Rules)).await
}
