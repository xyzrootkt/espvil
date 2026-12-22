{
  description = "ESPVil - ESP32-S3 handheld multi-tool development environment";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

    espidf = {
      url = "github:hnaderi/espidf-nix";
      inputs.nixpkgs.follows = "nixpkgs";
    };
  };

  outputs = {
    self,
    nixpkgs,
    espidf,
    ...
  }: let
    system = "x86_64-linux";

    pkgs = import nixpkgs {
      inherit system;

      overlays = [
        espidf.overlays.default
      ];

      config = {
        allowUnfree = true;
      };
    };

    inherit (pkgs) lib;
  in {
    devShells.${system}.default = pkgs.mkShell {
      name = "espvil-dev";

      packages = with pkgs; [
        # ESP-IDF
        esp-idf

        # Build system
        cmake
        ninja
        gnumake
        pkg-config
        ccache

        # C / C++
        gcc
        clang
        clang-tools
        llvm
        gdb

        # Rust host tools
        rustc
        cargo
        rustfmt
        clippy
        rust-analyzer

        # Python
        python3
        python3Packages.pip
        python3Packages.pyserial
        python3Packages.pillow
        python3Packages.pyyaml

        # USB and hardware diagnostics
        usbutils
        libusb1
        hidapi
        libftdi1
        dfu-util

        # Serial terminals
        picocom
        minicom

        # Graphics and assets
        SDL2
        imagemagick
        fontconfig
        freetype

        # Development utilities
        git
        git-lfs
        wget
        curl
        jq
        file
        which
        tree

        # Code quality
        cppcheck
        doxygen
        clang-tools

        # Nix development
        nixfmt-rfc-style
        statix
        deadnix
      ];

      shellHook = ''
        export IDF_TARGET="esp32s3"
        export PROJECT_NAME="espvil"

        export ESPVIL_ROOT="$PWD"

        export IDF_CCACHE_ENABLE=1
        export CCACHE_DIR="$PWD/.cache/ccache"

        export CMAKE_EXPORT_COMPILE_COMMANDS=ON

        mkdir -p "$CCACHE_DIR"

        echo ""
        echo "=========================================="
        echo "             ESPVIL DEVELOPMENT"
        echo "=========================================="
        echo ""
        echo "  Target:       ESP32-S3"
        echo "  Framework:    ESP-IDF"
        echo "  Language:     C / C++"
        echo "  Host tools:   Rust"
        echo "  UI:           LVGL / SDL2"
        echo "  USB:          CDC / HID"
        echo ""
        echo "  Build:        idf.py build"
        echo "  Configure:    idf.py menuconfig"
        echo "  Flash:        idf.py flash"
        echo "  Monitor:      idf.py monitor"
        echo "  Clean:        idf.py fullclean"
        echo ""
        echo "=========================================="
        echo ""
      '';
    };

    formatter.${system} = pkgs.nixfmt-rfc-style;
  };
}
