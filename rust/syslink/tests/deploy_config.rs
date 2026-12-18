//! deploy/server.toml.example is a config the server takes, and puts the matches service where the firewall opens it.

#[test]
fn the_official_template_loads() {
    product::install(spyagentmp_rules::PRODUCT);
    std::env::remove_var("SPYAGENTMP_SYSLINK_BIND");
    let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../../deploy/server.toml.example");
    let o = spyagentmp_syslink::Options::from_config(path).expect("the template loads");
    assert_eq!(o.bind.to_string(), "0.0.0.0:7003");
    let turn = o.turn.expect("TURN is on");
    assert_eq!((turn.host.as_str(), turn.port, turn.username.as_str()), ("216.238.102.237", 3480, "spyagentmp"));

    // The official server is listed at its infinitymp.dev name, and takes tokens addressed to its old ones (the mod
    // reads those as the new name: native/build_plugin.py RETIRED_SERVERS).
    let cfg = config::ServerConfig::load(path).expect("the template loads");
    assert_eq!(cfg.announce.endpoint, "https://spyagentmp.infinitymp.dev");
    assert_eq!(cfg.identity.url, "https://id.anarqz.dev", "the tokens' issuer stays");
    assert_eq!(cfg.identity.also_accept, ["https://spyagentmp.anarqz.dev", "http://216.238.102.237:7002"]);
}
