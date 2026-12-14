//! The game on the shared NPLN engine: GoldenEyeXBLAMP's identity ([`PRODUCT`]) and the game's rules ([`Rules`]).
//!
//! Every `GameRules` method has the answer of a game with no rules of its own (npln/rust/lobby/src/rules.rs). Add a
//! method only when the game's traffic shows it needs one, with a `lobby::testkit` test in tests/.

use lobby::GameRules;

/// GoldenEyeXBLAMP's names: seat tickets start with `gexb1.`, the server reads `GEXBLAMP_*` and keeps its files
/// in `gexblamp-data`. Beholder and the Identity Provider know the game as `gexblamp`.
pub const PRODUCT: product::Product = product::Product {
    name: "GoldenEyeXBLAMP",
    id: "gexblamp",
    game: "gexblamp",
    ticket_prefix: "gexb1",
    env_prefix: "GEXBLAMP",
    version: env!("CARGO_PKG_VERSION"),
};

/// The game's rules.
#[derive(Clone, Copy, Debug, Default)]
pub struct Rules;

impl GameRules for Rules {
    // Start with nothing. Typical first additions, once traces show them:
    //   fn default_tenant(&self) -> &str { "tenants/..." }
    //   fn capacity(&self, _mode: &str) -> Option<usize> { Some(8) }
    //   fn traces_documents(&self, _mode: &str) -> bool { true }   // while the game's flow is being learned
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_consistent() {
        assert_eq!(PRODUCT.id, "gexblamp");
        assert!(PRODUCT.game.len() <= 24 && PRODUCT.game.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit()));
    }
}
