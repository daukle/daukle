local probe = daukle.config.toolchains.probe

probe.seen = probe.mode
probe.mode = "overlay"
probe.host = daukle.host.os .. " " .. daukle.host.arch
