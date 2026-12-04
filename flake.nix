{
  description = "Civilization (SNES) static recompilation - native Linux build";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    imgui = {
      url = "github:ocornut/imgui/v1.92.5";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, imgui }:
    let
      lib = nixpkgs.lib;
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});

      # Tests that hash or scan the whole source tree.  Inside the Nix build the
      # CMake build directory lives in the source tree, so they cannot pass
      # there; the Windows CI excludes the same two.  Run them from a clean
      # checkout instead (see docs/BUILD-LINUX.md).
      treeScanningTests = "^(arch-v36-source-generated-provenance|v33-closed-authority)$";

      mkPackage = pkgs: pkgs.stdenv.mkDerivation {
        pname = "civilization-snes-recomp";
        version = lib.removeSuffix "\n" (builtins.head (builtins.match
          "Civilization \\(SNES\\) Static Recomp ([0-9.]+).*"
          (builtins.readFile ./VERSION.txt)));

        src = lib.fileset.toSource {
          root = ./.;
          fileset = lib.fileset.difference ./. (lib.fileset.unions [
            ./flake.nix
            ./flake.lock
            ./.github
          ]);
        };

        nativeBuildInputs = with pkgs; [ cmake ninja pkg-config python3 ];
        buildInputs = with pkgs; [ sdl3 ];

        cmakeFlags = [
          "-DCMAKE_BUILD_TYPE=Release"
          "-DCIVILIZATION_IMGUI_SOURCE_DIR=${imgui}"
          "-DCIVILIZATION_UI_FONT=${pkgs.dejavu_fonts}/share/fonts/truetype/DejaVuSans.ttf"
          "-DBUILD_TESTING=ON"
        ];

        doCheck = true;
        checkPhase = ''
          runHook preCheck
          ctest --output-on-failure -j $NIX_BUILD_CORES -E '${treeScanningTests}'
          runHook postCheck
        '';

        meta = {
          description = "Ahead-of-time static recompilation of Civilization (SNES, USA) - bring your own ROM";
          homepage = "https://github.com/Junior-Jones/Civilization-SNES-Static-Recomp";
          mainProgram = "civilization-snes-recomp";
          platforms = systems;
        };
      };
    in
    {
      packages = forAllSystems (pkgs: rec {
        civilization-snes-recomp = mkPackage pkgs;
        default = civilization-snes-recomp;
      });

      apps = forAllSystems (pkgs: rec {
        civilization-snes-recomp = {
          type = "app";
          program = lib.getExe self.packages.${pkgs.stdenv.hostPlatform.system}.default;
          meta.description = "Civilization (SNES) static recompilation launcher";
        };
        default = civilization-snes-recomp;
      });

      devShells = forAllSystems (pkgs:
        let
          # CIVILIZATION_IMGUI_SOURCE_DIR is read by CMake from the
          # environment, so a plain `cmake -S . -B build` works in the shell.
          mkDevShell = mkShell: mkShell {
            inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.default ];
            packages = with pkgs; [ clang-tools gdb ];
            CIVILIZATION_IMGUI_SOURCE_DIR = "${imgui}";
            CIVILIZATION_SNES_RECOMP_FONT = "${pkgs.dejavu_fonts}/share/fonts/truetype/DejaVuSans.ttf";
          };
        in
        {
          # GCC (the default certification compiler).
          default = mkDevShell pkgs.mkShell;
          # Clang, for the second compiler in the release matrix.
          clang = mkDevShell (pkgs.mkShell.override { stdenv = pkgs.clangStdenv; });
        });

      formatter = forAllSystems (pkgs: pkgs.nixfmt);
    };
}
