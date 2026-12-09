import os

Import("env")

board = env.BoardConfig()
PROJECT_DIR = env.subst("$PROJECT_DIR")
newlib_root = env.get("AC79_NEWLIB_ROOT") or os.path.join(PROJECT_DIR, "third_party", "ac79_min", "newlib")
board_variant = str(board.get("build.variant", "xiaodu_pcb")).strip()
board_src = str(board.get("build.board_src", "board_xiaodu.c")).strip()

# Global include paths visible to Framework, LDF libraries (lib/, .pio/libdeps/), and src/
env.Append(
    CPPPATH=[
        os.path.join(newlib_root, "include"),
        os.path.join(PROJECT_DIR, "os", "freertos"),
        os.path.join(PROJECT_DIR, "os", "freertos", "include"),
        os.path.join(PROJECT_DIR, "os", "port", "pi32v2"),
        os.path.join(PROJECT_DIR, "os", "osal"),
        os.path.join(PROJECT_DIR, "board"),
        os.path.join(PROJECT_DIR, "bt"),
        os.path.join(PROJECT_DIR, "core"),
        os.path.join(PROJECT_DIR, "platform", "ac79", "variants", board_variant),
        os.path.join(PROJECT_DIR, "net", "lwip", "src", "include"),
        os.path.join(PROJECT_DIR, "net", "lwip_port"),
        os.path.join(PROJECT_DIR, "net", "mbedtls", "include"),
        os.path.join(PROJECT_DIR, "net", "mbedtls_port"),
        os.path.join(PROJECT_DIR, "audio", "opus", "include"),
        os.path.join(PROJECT_DIR, "fs", "littlefs"),
    ]
)

# Assembly entry files linked directly as objects so _start is always present
env.Append(
    PIOBUILDFILES=[
        env.Object(os.path.join("$BUILD_DIR", "FrameworkAsm", "startup"), os.path.join(PROJECT_DIR, "board", "startup.S")),
        env.Object(os.path.join("$BUILD_DIR", "FrameworkAsm", "port_asm"), os.path.join(PROJECT_DIR, "os", "port", "pi32v2", "port_asm.S")),
    ]
)

board_src_filter = f"+<*.c> -<board_*.c> +<{board_src}>" if board_src else "+<*.c> -<board_*.c>"

# Core + FreeRTOS + Board + lwIP + mbedTLS + LittleFS + BT glue
framework_libs = [
    env.BuildLibrary(
        os.path.join("$BUILD_DIR", "FrameworkBoard"),
        os.path.join(PROJECT_DIR, "board"),
        src_filter=board_src_filter,
    ),
    env.BuildLibrary(
        os.path.join("$BUILD_DIR", "FrameworkOS"),
        os.path.join(PROJECT_DIR, "os"),
        src_filter="+<freertos/*.c> +<port/pi32v2/*.c> +<osal/*.c>",
    ),
    env.BuildLibrary(os.path.join("$BUILD_DIR", "FrameworkBT"), os.path.join(PROJECT_DIR, "bt")),
    env.BuildLibrary(os.path.join("$BUILD_DIR", "FrameworkLittleFS"), os.path.join(PROJECT_DIR, "fs", "littlefs")),
    env.BuildLibrary(
        os.path.join("$BUILD_DIR", "FrameworkLwIP"),
        os.path.join(PROJECT_DIR, "net", "lwip", "src"),
        src_filter="+<core/*.c> +<core/ipv4/*.c> +<api/*.c> +<netif/ethernet.c>",
    ),
    env.BuildLibrary(os.path.join("$BUILD_DIR", "FrameworkLwIPPort"), os.path.join(PROJECT_DIR, "net", "lwip_port")),
    env.BuildLibrary(
        os.path.join("$BUILD_DIR", "FrameworkNetGlue"),
        os.path.join(PROJECT_DIR, "net"),
        src_filter="+<wifi_glue.c> +<wifi_crypto.c>",
    ),
    env.BuildLibrary(
        os.path.join("$BUILD_DIR", "FrameworkMbedTLS"),
        os.path.join(PROJECT_DIR, "net", "mbedtls", "library"),
        src_filter=(
            "+<aes.c> +<asn1parse.c> +<asn1write.c> +<base64.c> +<bignum.c> "
            "+<chacha20.c> +<chachapoly.c> +<cipher.c> +<cipher_wrap.c> +<constant_time.c> "
            "+<ctr_drbg.c> +<ecdh.c> +<ecdsa.c> +<ecp.c> +<ecp_curves.c> "
            "+<entropy.c> +<entropy_poll.c> +<error.c> +<gcm.c> +<md.c> "
            "+<oid.c> +<pem.c> +<pk.c> +<pk_wrap.c> +<pkparse.c> "
            "+<platform.c> +<platform_util.c> +<poly1305.c> +<rsa.c> +<rsa_internal.c> "
            "+<sha1.c> +<sha256.c> +<sha512.c> +<ssl_ciphersuites.c> +<ssl_cli.c> "
            "+<ssl_msg.c> +<ssl_tls.c> +<x509.c> +<x509_crt.c>"
        ),
    ),
    env.BuildLibrary(os.path.join("$BUILD_DIR", "FrameworkMbedTLSPort"), os.path.join(PROJECT_DIR, "net", "mbedtls_port")),
    env.BuildLibrary(os.path.join("$BUILD_DIR", "FrameworkArduino"), os.path.join(PROJECT_DIR, "core")),
]

# Fixed-point libopus 1.4 with isolated Opus build defines & include paths
opus_env = env.Clone()
opus_env.Append(
    CPPDEFINES=[
        "HAVE_CONFIG_H",
        "OPUS_BUILD",
        "FIXED_POINT",
        "DISABLE_FLOAT_API",
        "VAR_ARRAYS",
    ],
    CCFLAGS=[
        "-Wno-unused-variable",
        "-Wno-unused-function",
        "-Wno-sign-compare",
        "-Wno-shift-negative-value",
    ],
    CPPPATH=[
        os.path.join(PROJECT_DIR, "audio", "opus_port"),
        os.path.join(PROJECT_DIR, "audio", "opus", "include"),
        os.path.join(PROJECT_DIR, "audio", "opus", "celt"),
        os.path.join(PROJECT_DIR, "audio", "opus", "silk"),
        os.path.join(PROJECT_DIR, "audio", "opus", "silk", "fixed"),
    ],
)
framework_libs.append(
    opus_env.BuildLibrary(
        os.path.join("$BUILD_DIR", "FrameworkOpus"),
        os.path.join(PROJECT_DIR, "audio", "opus"),
        src_filter="+<src/*.c> +<celt/*.c> +<silk/*.c> +<silk/fixed/*.c>",
    )
)

# Whitelisted proprietary RF/BT baseband archives
rf_libs = [
    env.File(os.path.join(PROJECT_DIR, "third_party", "ac79_min", "lib", name))
    for name in ("wl_wifi.a", "wl_rf_common.a", "wpasupplicant.a", "hsm.a", "btctrler.a")
]

env.Append(LIBS=framework_libs + rf_libs)
