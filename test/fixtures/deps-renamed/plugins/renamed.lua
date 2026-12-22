daukle.plugin{ api = 1, uses = { "read", "parse" } }

daukle.source{
  name = "path",
  load = function()
    local versions = daukle.parse(daukle.read("producer/versions.toml"), "versions.toml").versions
    local project = daukle.parse(daukle.read("producer/producer.toml"), "producer.toml")
    project.modules.ir.gradle.seen = versions["on x"]
    return project
  end,
}
