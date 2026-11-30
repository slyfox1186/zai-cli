# zai-cli

A Linux command-line client for Z.AI standard Chat Completions. It accepts a question on the command line or stdin, attaches line-numbered text files, streams the answer to stdout, and saves completed conversations for follow-up questions.

## Start here

After building and installing the executable, run these commands in your shell. Network commands require a browser User-Agent string in `USER_AGENT` and a standard Z.AI API key. Export the variables before refreshing the catalog or asking a question.

```bash
zai-cli --version
zai-cli status
zai-cli show
zai-cli find --refresh
zai-cli show glm-5.4
```

Terminal help uses green section headings and cyan command and option names. A nonempty `NO_COLOR` disables color. Redirected output is plain by default; set `CLICOLOR_FORCE=1` for a color-aware pager.

Export `ZAI_API_KEY` in the shell that launches the program. A nonempty value takes precedence over a locally stored key. `status` checks that the key is available locally. It sends no request to Z.AI. To enter a key without putting its value in shell history:

```bash
read -rsp 'Z.AI standard API key: ' ZAI_API_KEY
printf '\n'
export ZAI_API_KEY
```

Alternatively, `auth set` or `login` reads a key with terminal echo disabled or from piped stdin. It stores the key using `systemd-creds --user` after an encryption and decryption check. Use `auth set --replace` to replace it. `logout` removes the stored credential. An exported key stays available until you unset it in your shell.

## GLM-5.4 availability

Run `zai-cli find --refresh` to see which model IDs Z.AI lists for your key. The client sends a Bearer-authenticated GET to the standard models endpoint and stores the IDs and check time privately. Offline commands distinguish local profiles, legacy public-schema caches, and authenticated snapshots.

You can select the exact `glm-5.4` ID immediately, including on a fresh installation or with an older cache. A question makes one potentially billed request to the standard API. A provider rejection is reported directly. HTTP 429 with Z.AI code `1113` means the standard API balance is insufficient or the account lacks a resource package. [Error reference](https://docs.z.ai/api-reference/api-code) · [GLM-5.4 model guide](https://docs.z.ai/guides/llm/glm-5.4) · [Standard API keys](https://docs.z.ai/devpack/notice/api-key-management)

```bash
zai-cli -m glm-5.4 --session review --role review \
    -f 'src/*.hpp' 'Which API contracts need clarification?'
zai-cli --session review 'Explain the first finding.'
```

## Questions and local records

- `-f FILE` accepts a literal path or a quoted glob. Repeat it for each selection. Files are packed with paths and line numbers. The limit is 1 MiB per file and 4 MiB for the combined messages including session history.
- `--role review` requests a structured review. The default role sends the question as written. Add instructions with `-s TEXT` or `-s @FILE`. Use `-- -` to read a question from stdin. Use `--` before a literal question that starts with a dash or matches a command name.
- A named session pins its model and system instructions. Only a complete response advances its history. For GLM-5.4 sessions the client keeps the provider's reasoning fields in private session history for the next request. The answer file and stdout contain visible answer text. [Thinking history](https://docs.z.ai/guides/capabilities/thinking-mode)
- `show` lists models from the last refresh and local profiles. `show MODEL` prints model information and available pricing. `save ALIAS MODEL`, `list` and `remove ALIAS` manage local aliases. The same commands work under `models`.
- `group add NAME MODEL,MODEL`, `group list` and `group remove NAME [MODEL,MODEL]` manage groups. `-g NAME` sends one request per distinct member after validating all members. Each member has a separate history when a session is named. A failed member may have been billed.
- `spend --since today|7d|30d|all` summarizes estimated charges from local calls. Known estimates use the price snapshot and provider-reported uncached input, cached input and output counts. GLM-5.4 pricing is unknown. Missing counts or rates remain unknown. If a ledger line contains incomplete JSON, the command reports partial totals from the readable records and exits 7. The billing console is the source for actual charges. [Z.AI pricing](https://docs.z.ai/guides/overview/pricing)
- Output limits and reasoning controls depend on the model. `--max-output-tokens N` sets an explicit limit within the client's 128K ceiling. For GLM-5.4 the client normally omits both the token budget and reasoning parameters. An explicit token budget is sent as `max_tokens`; acceptance of that option for GLM-5.4 is unverified. An explicit effort without a documented mapping exits before transmission.
- State lives under `$XDG_STATE_HOME/zai-cli` or `~/.local/state/zai-cli`. Refresh validates the complete response before replacing the snapshot. A directory sync error after replacement reports that the new snapshot may be lost on power failure. The client checks ownership and permissions, creates directories with mode 0700 and files with mode 0600. Answers and sessions are private plaintext. Each attempted completion has a pending spending record and a separate outcome when available. A process or network failure can leave a partial answer or unknown charge. The client sends each completion once.
- The binary sends `USER_AGENT` from the environment. When unset, it reads the value from an interactive Bash shell. Provider selection, OpenRouter OAuth, management keys and account balance queries are specific to OpenRouter.

| Exit | Meaning |
| --- | --- |
| 0 | Success |
| 1 | Internal error |
| 2 | Invalid command, input or unsupported option |
| 3 | Request refused locally, including a busy session |
| 4 | Model or group unavailable or ambiguous |
| 5 | API, response validation or network failure |
| 6 | Incomplete answer |
| 7 | Configuration or local state error |
| 8 | Interrupted |
| 9 | Could not confirm durable storage after the request. Inspect the saved data before any retry |

## Build and verify

Use CMake 3.30 or later, GCC with C++26 support and libstdc++, libcurl, OpenSSL, CLI11 and nlohmann/json development headers. The GCC 16.2 build was tested with CLI11 2.7.2 and nlohmann/json 3.12.0. For the loopback tests, use Node.js with native TypeScript support. The build script uses installed headers or the headers already downloaded by the sibling OpenRouter project. You can pass `-DCLI11_INCLUDE_DIR=/path/to/include` and `-DJSON_INCLUDE_DIR=/path/to/include` to select other existing header locations.

```bash
./build.sh -DZAI_TESTS=ON
node tests/cli.mts
```

The Node test runs the compiled command through a loopback-only entry point, synthetic responses and a test credential helper. The production executable has a fixed HTTPS completion endpoint. The build places it at `build/gcc/zai-cli`.

[The provider contract](ZAI_API.md) records the GLM-5.4 evidence and the limits of verification. To put the built executable on your PATH, use `cmake --install build/gcc --prefix "$HOME/.local"` from the project directory.
