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
}
