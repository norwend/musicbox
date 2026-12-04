{
  description = "MusicBox: окружение разработки сервера";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

  outputs = { self, nixpkgs }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };

      # Серверные зависимости (C++23-модули требуют GCC >= 15 или Clang >= 19).
      serverDeps = with pkgs; [ boost sqlite taglib nlohmann_json ffmpeg pkg-config zlib openssl cacert python3 ];

      serverShell = pkgs.mkShell {
        packages = [ pkgs.gcc16 pkgs.cmake pkgs.ninja ] ++ serverDeps;
        shellHook = ''
          export CMAKE_PREFIX_PATH="${pkgs.boost.dev}:${pkgs.boost}:${pkgs.sqlite.dev}:${pkgs.sqlite}:${pkgs.taglib}:${pkgs.nlohmann_json}:$CMAKE_PREFIX_PATH"
          export BOOST_ROOT="${pkgs.boost.dev}"
          export PKG_CONFIG_PATH="${pkgs.sqlite.dev}/lib/pkgconfig:${pkgs.taglib}/lib/pkgconfig:$PKG_CONFIG_PATH"
          export LIBRARY_PATH="${pkgs.zlib}/lib:''${LIBRARY_PATH:-}"
        '';
      };
    in {
      devShells.${system}.server = serverShell;
    };
}
