//! The GoldenEyeXBLAMP server, `server` (`server.exe` on Windows): the shared NPLN server program (`npln/rust/server`, which
//! says what its commands are) as GoldenEyeXBLAMP, with the game's rules.

#[tokio::main]
async fn main() {
    npln_server::run(gexblamp_rules::PRODUCT, std::sync::Arc::new(gexblamp_rules::Rules)).await
}
