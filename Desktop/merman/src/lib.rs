use merman::svg::{
    CssOverridePolicy, HostTheme, HostThemeAppearance, Presentation, PresentationProfile,
    RenderResourcePolicy, ScopedCssPostprocessor, SvgPipeline, ThemeRole,
};
use merman::{
    Engine, OperationControl, RenderOutput, RenderRequest, Renderer, SvgEnvironment, SvgRequest,
};
use serde_json::Value;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::{Arc, OnceLock};
use std::time::Duration;

#[repr(C)]
pub struct MermaidBuffer {
    data: *mut u8,
    size: usize,
}

impl MermaidBuffer {
    fn from_vec(bytes: Vec<u8>) -> Self {
        let size = bytes.len();
        let data = Box::into_raw(bytes.into_boxed_slice()) as *mut u8;
        Self { data, size }
    }
}

const MODERN_SCOPED_CSS: &str = r#"
.node rect,
.node circle,
.node ellipse,
.node polygon,
.node path {
  stroke-width: 1.4px;
}
.cluster rect {
  stroke-width: 1.2px;
  stroke-dasharray: 5 3;
}
.flowchart-link,
.edgePath .path,
.transition {
  stroke-width: 1.5px;
  stroke-linecap: round;
  stroke-linejoin: round;
}
.edgeLabel rect {
  opacity: 0.92;
}
"#;

const DEFAULT_LIGHT_ROLES: &[(ThemeRole, &str)] = &[
    (ThemeRole::Canvas, "#ffffff"),
    (ThemeRole::Surface, "#f7f9fc"),
    (ThemeRole::SurfaceAlt, "#eff3f8"),
    (ThemeRole::SurfaceMuted, "#e2e8f0"),
    (ThemeRole::Text, "#1e293b"),
    (ThemeRole::SubtleText, "#526074"),
    (ThemeRole::Border, "#7e94b8"),
    (ThemeRole::Line, "#5e7699"),
    (ThemeRole::EdgeLabelBackground, "#ffffff"),
    (ThemeRole::ClusterBackground, "#f3f6fa"),
    (ThemeRole::ClusterBorder, "#cbd5e1"),
    (ThemeRole::NoteBackground, "#fffbeb"),
    (ThemeRole::NoteBorder, "#f59e0b"),
    (ThemeRole::NoteText, "#78350f"),
    (ThemeRole::ActorBackground, "#eef4ff"),
    (ThemeRole::ActorBorder, "#6b8fd4"),
    (ThemeRole::ActorText, "#1e293b"),
    (ThemeRole::ActivationBackground, "#e2ecff"),
    (ThemeRole::ActivationBorder, "#7e94b8"),
    (ThemeRole::Error, "#dc2626"),
    (ThemeRole::Warning, "#d97706"),
    (ThemeRole::Success, "#059669"),
];

const DEFAULT_LIGHT_PALETTE: &[&str] = &[
    "#3b82f6", "#10b981", "#f59e0b", "#8b5cf6", "#06b6d4", "#ec4899", "#f97316", "#6366f1",
];

const DEFAULT_DARK_ROLES: &[(ThemeRole, &str)] = &[
    (ThemeRole::Canvas, "#1e2026"),
    (ThemeRole::Surface, "#272c36"),
    (ThemeRole::SurfaceAlt, "#303744"),
    (ThemeRole::SurfaceMuted, "#3b4454"),
    (ThemeRole::Text, "#e5e7eb"),
    (ThemeRole::SubtleText, "#a8b3c4"),
    (ThemeRole::Border, "#5f708d"),
    (ThemeRole::Line, "#8b9bb4"),
    (ThemeRole::EdgeLabelBackground, "#1e2026"),
    (ThemeRole::ClusterBackground, "#232832"),
    (ThemeRole::ClusterBorder, "#475569"),
    (ThemeRole::NoteBackground, "#3a2e14"),
    (ThemeRole::NoteBorder, "#f59e0b"),
    (ThemeRole::NoteText, "#fef3c7"),
    (ThemeRole::ActorBackground, "#2c3648"),
    (ThemeRole::ActorBorder, "#6b8fd4"),
    (ThemeRole::ActorText, "#e5e7eb"),
    (ThemeRole::ActivationBackground, "#36445c"),
    (ThemeRole::ActivationBorder, "#64748b"),
    (ThemeRole::Error, "#f87171"),
    (ThemeRole::Warning, "#fbbf24"),
    (ThemeRole::Success, "#34d399"),
];

const DEFAULT_DARK_PALETTE: &[&str] = &[
    "#60a5fa", "#34d399", "#fbbf24", "#a78bfa", "#22d3ee", "#f472b6", "#fb923c", "#818cf8",
];

const ROLE_KEYS: &[(ThemeRole, &str)] = &[
    (ThemeRole::Canvas, "canvas"),
    (ThemeRole::Surface, "surface"),
    (ThemeRole::SurfaceAlt, "surfaceAlt"),
    (ThemeRole::SurfaceMuted, "surfaceMuted"),
    (ThemeRole::Text, "text"),
    (ThemeRole::SubtleText, "subtleText"),
    (ThemeRole::Border, "border"),
    (ThemeRole::Line, "line"),
    (ThemeRole::EdgeLabelBackground, "edgeLabelBackground"),
    (ThemeRole::ClusterBackground, "clusterBackground"),
    (ThemeRole::ClusterBorder, "clusterBorder"),
    (ThemeRole::NoteBackground, "noteBackground"),
    (ThemeRole::NoteBorder, "noteBorder"),
    (ThemeRole::NoteText, "noteText"),
    (ThemeRole::ActorBackground, "actorBackground"),
    (ThemeRole::ActorBorder, "actorBorder"),
    (ThemeRole::ActorText, "actorText"),
    (ThemeRole::ActivationBackground, "activationBackground"),
    (ThemeRole::ActivationBorder, "activationBorder"),
    (ThemeRole::Error, "error"),
    (ThemeRole::Warning, "warning"),
    (ThemeRole::Success, "success"),
];

fn build_host_theme(theme_json: Option<&str>) -> HostTheme {
    let parsed = theme_json
        .filter(|value| !value.trim().is_empty())
        .and_then(|value| serde_json::from_str::<Value>(value).ok());
    let object = parsed.as_ref().and_then(Value::as_object);
    let dark = object
        .and_then(|map| map.get("dark"))
        .and_then(Value::as_bool)
        .unwrap_or(false);

    let mut theme = HostTheme::new().with_appearance(if dark {
        HostThemeAppearance::Dark
    } else {
        HostThemeAppearance::Light
    });

    let font_family = object
        .and_then(|map| map.get("fontFamily"))
        .and_then(Value::as_str)
        .filter(|value| !value.trim().is_empty())
        .unwrap_or("Inter, Noto Sans, Segoe UI, Roboto, sans-serif");
    if let Ok(updated) = theme.clone().try_with_font_family(font_family) {
        theme = updated;
    }

    let font_size = object
        .and_then(|map| map.get("fontSize"))
        .and_then(Value::as_str)
        .filter(|value| !value.trim().is_empty())
        .unwrap_or("13.5px");
    if let Ok(updated) = theme.clone().try_with_font_size(font_size) {
        theme = updated;
    }

    let default_roles = if dark {
        DEFAULT_DARK_ROLES
    } else {
        DEFAULT_LIGHT_ROLES
    };
    for &(role, fallback) in default_roles {
        let override_value = object
            .and_then(|map| {
                ROLE_KEYS
                    .iter()
                    .find(|(candidate, _)| *candidate == role)
                    .and_then(|(_, key)| map.get(*key))
            })
            .and_then(Value::as_str);
        let value = override_value.unwrap_or(fallback);
        if let Ok(updated) = theme.clone().try_with_role(role, value) {
            theme = updated;
        } else if let Ok(updated) = theme.clone().try_with_role(role, fallback) {
            theme = updated;
        }
    }

    let default_palette = if dark {
        DEFAULT_DARK_PALETTE
    } else {
        DEFAULT_LIGHT_PALETTE
    };
    let custom_palette: Vec<&str> = object
        .and_then(|map| map.get("seriesPalette"))
        .and_then(Value::as_array)
        .map(|items| items.iter().filter_map(Value::as_str).collect())
        .unwrap_or_default();
    if !custom_palette.is_empty() {
        if let Ok(updated) = theme.clone().try_with_series_palette(custom_palette) {
            theme = updated;
        } else if let Ok(updated) = theme.clone().try_with_series_palette(default_palette.iter().copied()) {
            theme = updated;
        }
    } else if let Ok(updated) = theme
        .clone()
        .try_with_series_palette(default_palette.iter().copied())
    {
        theme = updated;
    }

    theme
}

// QtSvg implements a smaller SVG/CSS subset than browser-grade SVG engines.
// Resolve the style cascade and shape text into vector outlines before handing
// the SVG to Qt, so complex Mermaid selectors do not turn nodes black.
fn normalize_svg(svg: &str) -> Result<Vec<u8>, String> {
    static FONTS: OnceLock<Arc<usvg::fontdb::Database>> = OnceLock::new();
    let fonts = FONTS.get_or_init(|| {
        let mut database = usvg::fontdb::Database::new();
        #[cfg(target_os = "android")]
        {
            database.load_fonts_dir("/system/fonts");
            database.set_sans_serif_family("Roboto");
        }
        #[cfg(not(target_os = "android"))]
        database.load_system_fonts();
        Arc::new(database)
    });
    let mut options = usvg::Options {
        fontdb: Arc::clone(fonts),
        ..Default::default()
    };
    // Never resolve paths from diagram content on the host filesystem.
    options.image_href_resolver.resolve_string = Box::new(|_, _| None);
    let tree = usvg::Tree::from_str(svg, &options).map_err(|error| error.to_string())?;
    Ok(tree.to_string(&usvg::WriteOptions::default()).into_bytes())
}

fn render(source: &str, theme_json: Option<&str>) -> Result<Vec<u8>, String> {
    if source.len() > 128 * 1024 {
        return Err("Mermaid source is too large".into());
    }
    let resolved = Presentation::new()
        .with_profile(PresentationProfile::MermanModern)
        .with_theme(build_host_theme(theme_json))
        .resolve();
    let pipeline = SvgPipeline::resvg_safe().with_postprocessor(
        ScopedCssPostprocessor::new(MODERN_SCOPED_CSS)
            .with_override_policy(CssOverridePolicy::StripExistingImportant),
    );
    let request = SvgRequest {
        environment: SvgEnvironment::deterministic()
            .with_resource_policy(RenderResourcePolicy::interactive()),
        // Convert HTML labels into SVG-compatible text for native Qt rendering
        // and apply LyraLab's modern stroke/cluster refinements.
        pipeline: Some(pipeline),
        presentation: resolved.render_policy(),
        ..SvgRequest::default()
    };
    let output = Renderer::new()
        .with_engine(resolved.materialize_engine(Engine::new()))
        .render(RenderRequest::svg(
            source,
            OperationControl::new().with_deadline(Duration::from_secs(3)),
            request,
        ))
        .map_err(|error| error.to_string())?;
    match output {
        RenderOutput::Svg(Some(svg)) => normalize_svg(svg.svg()),
        _ => Err("No Mermaid diagram detected".into()),
    }
}

// Buffer ownership passes to the caller on both success and failure.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn lyralab_render_mermaid(
    source: *const u8,
    size: usize,
    theme_json: *const u8,
    theme_size: usize,
    output: *mut MermaidBuffer,
) -> bool {
    if source.is_null() || output.is_null() {
        return false;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let bytes = unsafe { std::slice::from_raw_parts(source, size) };
        let source = std::str::from_utf8(bytes).map_err(|error| error.to_string())?;
        let theme = if theme_json.is_null() || theme_size == 0 {
            None
        } else {
            let theme_bytes = unsafe { std::slice::from_raw_parts(theme_json, theme_size) };
            Some(std::str::from_utf8(theme_bytes).map_err(|error| error.to_string())?)
        };
        render(source, theme)
    }));
    let (success, bytes) = match result {
        Ok(Ok(bytes)) => (true, bytes),
        Ok(Err(error)) => (false, error.into_bytes()),
        Err(_) => (false, b"Mermaid renderer failed".to_vec()),
    };
    unsafe { output.write(MermaidBuffer::from_vec(bytes)) };
    success
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn lyralab_free_mermaid_buffer(buffer: MermaidBuffer) {
    if !buffer.data.is_null() {
        let slice = std::ptr::slice_from_raw_parts_mut(buffer.data, buffer.size);
        unsafe { drop(Box::from_raw(slice)) };
    }
}
