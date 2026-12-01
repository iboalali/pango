//! The tile demo with stock libadwaita: one `AdwSpringAnimation` per tile edge in a `gtk::Fixed`.

fn main() -> gtk::glib::ExitCode {
    shape_cache_demo::demo::run(shape_cache_demo::demo::Variant::Libadwaita)
}
