# The `mcp_servers` plugin

The Model Context Protocol (MCP) servers of the Mr.Spawner agent: the plugin
connects the MCP servers of the configuration of the agent, publishes the tools
the servers discovered with the tool bus of the agent and gives the agent access
to the resources and the prompts of the servers with its gateway tools.

| | |
|---|---|
| Plugin name | `mcp_servers` |
| Library | `src/plugins/McpServers` (the `McpServers` target) |
| Interfaces | `IPlugin`, `IMcpServerProvider`, `IToolProvider` |
| Configuration | `mcpServersPath` (the `-mcpServersPath` option of the agent) |
| Provides | the MCP servers of the agent and the 4 gateway tools |

## The MCP configuration of the plugin

The plugin scans the MCP configuration paths in this order (the first definition
of a server name wins, so a server can be overridden by a more specific
configuration file):

1. the configured MCP configuration (the `mcpServersPath` setting, the
   `-mcpServersPath` option of the agent) - a JSON configuration file or a
   directory, whose `*.json` files are scanned in the name order,
2. the standard agent MCP directory (`~/.agents/mcp`).

Two document shapes are supported (the map shape is the shape of the MCP client
configuration files of the other MCP clients):

```json
{ "mcpServers": { "filesystem": { "transport": "stdio", "command": "npx",
  "args": ["-y", "@modelcontextprotocol/server-filesystem"], "roots":
  ["file:///tmp"], "purpose": "file" } } }
```

```json
[ { "name": "filesystem", "command": "npx", "args": ["-y", "server"] } ]
```

The fields of a server definition:

| Field | Transports | Description |
|-------|------------|-------------|
| `name` | both | the unique name of the server (the key of the map shape) |
| `displayName` | both | the human readable name (default: `name`) |
| `description` | both | the description shown to the AI model |
| `purpose` | both | `code`, `data`, `search`, `database`, `file`, `web`, `ai`, `system` |
| `transport` | both | `stdio` (the default) or `http` (the Streamable HTTP) |
| `command` | stdio | the executable of the MCP server process (required) |
| `args` | stdio | the command line arguments of the process |
| `env` | stdio | the extra environment variables of the process |
| `cwd` | stdio | the working directory of the process |
| `url` | http | the endpoint URL of the MCP server (required) |
| `headers` | http | the extra HTTP headers of the requests |
| `roots` | both | the workspace URIs exposed with the `roots/list` request |
| `autoConnect` | both | `true`: the plugin connects at the initialization |
| `requiresApproval` | both | `true`: the connection needs a user approval |
| `sampling` | both | `true` (or `ask`/`allow`): the agent approves the sampling requests |
| `elicitation` | both | `true` (or `ask`/`allow`): the agent answers the elicitation requests |
| `requestTimeoutMs` | both | the timeout of one MCP request (default 30000) |

A server definition that the plugin cannot use (an unknown transport, a missing
`command`/`url`) is a configuration error: it is reported in the log and in the
`configurationErrors` field of the plugin data, and the other servers of the
configuration stay usable (one broken definition does not disable the plugin).

The server initiated requests (the sampling and the elicitation requests of a
server) are answered only for the servers that allow them - **deny by default**.

## The configuration of the plugin

| Setting | Description |
|---------|-------------|
| `mcpServersPath` | The MCP server configuration of the plugin: a JSON file with the server definitions or a directory with `*.json` configuration files (the `-mcpServersPath` option of the agent). |

```ini
; ~/.config/QuasarApp/MrSpawner.ini
[General]
mcpServersPath=/path/to/my/mcp-servers.json
```

## The gateway tools of the plugin

| Tool | Parameters | Description |
|------|------------|-------------|
| `mcp_list_servers` | none | Lists the MCP servers of the agent with their transport, connection state, capabilities and the number of their discovered tools, resources and prompts. |
| `mcp_read_resource` | `uri` (required), `server` | Reads the content of one MCP resource of the connected servers. |
| `mcp_get_prompt` | `name` (required), `server`, `arguments` | Renders one MCP prompt template of the connected servers. |
| `mcp_connect_server` | `name` (required) | Connects one configured MCP server (the initialize handshake of the protocol). |

The tools the connected servers discovered are published into the tool bus of
the agent with the `<server>_<tool>` names, so the agent calls them like any
other tool of the agent.

## The use cases of the plugin

### 1. Connect the MCP servers of the project

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "List the files of the /tmp directory." \
    -mcpServersPath ../examples/mcp-servers.json
```

[../../examples/mcp-servers.json](../../examples/mcp-servers.json) is the
example configuration of this use case: one stdio server (an MCP server process
the plugin starts) and one Streamable HTTP server (an MCP server of the network
the plugin connects to).

### 2. Install the MCP servers of the user permanently

A `*.json` configuration file of the standard agent MCP directory
(`~/.agents/mcp`) is read by every run of the agent, without any option:

```sh
mkdir -p ~/.agents/mcp
cp my-mcp-servers.json ~/.agents/mcp/my-mcp-servers.json
```

### 3. Connect the servers at the start up (the `autoConnect` field)

A server configured with `"autoConnect": true` is connected after the
initialization of the plugin with a queued invocation: the plugin initialization
does not run the MCP handshake of the servers, so an unreachable server does not
stall the loading of the plugin and of the agent. The connections run in the
event loop of the host application - the host knows about it with
`IPluginManager::hasPendingInitialization()` and the `deferredWorkFinished()`
signal of the plugin manager, and the connections are bounded by the
`requestTimeoutMs` of their configuration.

### 4. Let the agent use the tools, the resources and the prompts of the servers

The tools the servers discovered are published into the tool bus of the agent
with the `<server>_<tool>` names; the agent reads the resources of the servers
with the `mcp_read_resource` tool, renders their prompt templates with the
`mcp_get_prompt` tool, lists the servers with the `mcp_list_servers` tool and
connects a configured server with the `mcp_connect_server` tool (the servers
that are not connected at the start up are connected with it on demand).

### 5. Guard the servers that change the system (the approval, the sampling and the elicitation)

* a server configured with `"requiresApproval": true` needs the approval of the
  user before the agent connects to it,
* the sampling requests (a server asks the agent to run a model) and the
  elicitation requests (a server asks the user for a value) are answered only for
  the servers that allow them with the `sampling`/`elicitation` fields - deny by
  default.

## The verification of this documentation

The `mcpServersTest` slot of the test suite
(`tests/units/mcpserverstest.cpp`) verifies the plugin: the configuration loading
(the map and the directory shapes, the server fields, the configuration errors of
an invalid server definition), the Streamable HTTP protocol of the plugin against
the HTTP fixture server of the test (the initialize handshake, the tool calls, the
sampling and the elicitation requests), the stdio transport (the MCP server
process of the test executable), the reconnect and the shutdown window of a
broken transport, the exposure of the discovered tools with the tool bus of the
agent and the `mcp_connect_server` gateway tool. The `mcpServerTest` slot verifies
the MCP server contract of the plugin and the `documentationTest` slot verifies
that this document exists and that the `mcpServersPath` setting it documents is a
setting the plugin really reads.
