//! Every complete code block of the language reference must compile, and behave the same on both simulators.

mod common;
use common::*;
use n2d_hdl::{ast::TopItem, elaborate, parser::Program};
use std::rc::Rc;
use std::sync::Arc;

#[test]
fn language_reference_examples() {
    let text = std::fs::read_to_string(repo("docs/hdl/LANGUAGE.md")).unwrap();
    let blocks: Vec<&str> = text.split("```nhdl\n").skip(1).filter_map(|b| b.split("```").next()).collect();
    assert!(blocks.len() >= 12);
    let mut modules = 0;
    for b in blocks {
        // The import only illustrates the syntax.
        let mut src = b.replace("import \"types.nhdl\";", "");
        src.push_str("\nmodule Empty() {}\n");
        let p = Rc::new(Program::from_source("LANGUAGE.md", &src));
        for m in &p.items {
            let TopItem::Module(m) = m else { continue };
            let d = match elaborate(&p, &m.name.s, &[]) {
                Ok(c) => Arc::new(c.design),
                Err(e) => panic!("{e}"),
            };
            check_equiv(&d, 200, 7);
            modules += 1;
        }
    }
    assert!(modules >= 14, "{modules}");
}
