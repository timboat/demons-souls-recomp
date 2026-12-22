fn main() {
    // Co-op's join codes and the router's internet address: the game's own C++ (src/coop.rs calls it).
    let project = std::path::Path::new("../../../project");
    for f in ["ds_joincode.cpp", "ds_joincode.h", "ds_upnp.cpp", "ds_upnp.h"] {
        println!("cargo:rerun-if-changed={}", project.join(f).display());
    }
    cc::Build::new()
        .cpp(true)
        .std("c++17")
        .file(project.join("ds_joincode.cpp"))
        .file(project.join("ds_upnp.cpp"))
        .compile("ds_coop_net");
    tauri_build::build()
}
