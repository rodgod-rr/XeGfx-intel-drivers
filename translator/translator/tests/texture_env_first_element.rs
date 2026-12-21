//! ANGLE hands a fragment shader's textures to its helper in a local `array<TextureEnv, N>` of texture and sampler
//! addresses. Metal's front end stores element 0's texture through `bitcast ptr %envs to ptr` and every other member through
//! a GEP. Element 0 alone was not forwarded to the inlined helper, so the module was refused and the WebGL context was lost:
//! xterm.js picks one of 16 glyph textures this way (the first terminal opened in an Electron app went white).
use metal2vulkan::passes::{Stage, TransformOptions};
use metal2vulkan::{disassemble, inline_and_forward_object_fields, translate_native_no_retry_constructed_with_options};

const PAGES: &str = include_str!("fixtures/gl/texture_env_array_three_pages.ll");

#[test]
fn every_page_including_the_first_reaches_its_own_sample_call() {
    let text = inline_and_forward_object_fields(PAGES).expect("the retry form differs");
    let spv = translate_native_no_retry_constructed_with_options(&text, Stage::Fragment, TransformOptions::default())
        .unwrap_or_else(|e| panic!("the shader must translate: {e}"));
    let asm = disassemble(&spv).expect("disassemble");
    let samples = asm.lines().filter(|l| l.contains("OpImageSample")).count();
    assert_eq!(samples, 3, "one sample per page, none folded to zero:\n{asm}");
}
