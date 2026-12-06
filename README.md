# zai-cli

Ask a Z.AI language model a question from a Linux terminal. You can give it a text file, pipe in the output of a command, or pick up a conversation where you left off. The answer streams to standard output, so you can read it as it arrives or save it with ordinary shell redirection.

When tomorrow’s handoff is buried in meeting notes, ask for the tasks and owners in one pass.

```bash
zai-cli -m glm-5.3-flash -f meeting-notes.md -- \
  'What is due tomorrow? List each task with its owner. Flag anything missing an owner.'
```

The model receives your question and a line-numbered copy of `meeting-notes.md`. You can ask it to cite the lines behind an answer and check them yourself. Each question goes directly to Z.AI’s standard API and can incur a charge. Use a model enabled for your key; `glm-5.3-flash` is the example used below.

## Install on Linux

You’ll need Bash, CMake 3.30 or newer, GCC with C++26 support (`g++` and libstdc++), and development headers for libcurl and OpenSSL. CMake uses installed CLI11 and nlohmann/json headers when available. For each missing library it downloads a checksum-verified upstream release into the build directory (CLI11 2.7.2 or nlohmann/json 3.12.0). The download uses the browser User-Agent from `USER_AGENT`.

```bash
git clone https://github.com/slyfox1186/zai-cli.git
cd zai-cli
./build.sh
```

`./build.sh` builds with GCC using the available CPU count (`nproc`) and installs the executable to `$HOME/.local/bin/zai-cli`. Run `zai-cli --version` from any directory to verify it. If `$HOME/.local/bin` is missing from your `PATH`, the script prints the shell commands to add it.

## Set up your key and ask your first question

Get a standard API key from Z.AI. In Bash, these commands read it without displaying it or putting the value in your shell history. Network commands also require `USER_AGENT`. If you haven’t set it, the commands below prompt for it. You can copy its value by typing `navigator.userAgent` in your browser’s developer console. [Z.AI API keys](https://z.ai/manage-apikey/apikey-list)

```bash
read -rsp 'Z.AI standard API key: ' ZAI_API_KEY
printf '\n'
export ZAI_API_KEY

if [[ -z ${USER_AGENT:-} ]]; then
    read -rp 'Browser User-Agent: ' USER_AGENT
fi
export USER_AGENT
```

From the cloned project directory:

```bash
zai-cli status
zai-cli find --refresh
zai-cli show glm-5.3-flash
zai-cli -m glm-5.3-flash -f build.sh -- 'Which C++ compiler does this script select? Quote the line that selects it.'
```

`status` checks that the CLI can read a local credential. `find --refresh` checks the key against Z.AI’s model catalog and saves the model IDs for later. `show MODEL` displays the local model profile, including known limits and prices. Only the final command asks for a completion. The build script passes `-DCMAKE_CXX_COMPILER=g++` to CMake, so you can check the first answer against the source.

If you prefer to keep a key across shells, run `zai-cli auth set` (also available as `login`). It stores an encrypted credential using `systemd-creds --user`. Use `auth set --replace` to replace it or `logout` to remove it. An exported `ZAI_API_KEY` takes precedence. To stop using an exported key, run `unset ZAI_API_KEY`.

## Everyday uses

### Work through a long document

Attach the file once and give the conversation a name. These example commands assume you have a file named `handbook.md` in the working directory.

```bash
zai-cli -m glm-5.3-flash --session handbook -f handbook.md -- \
  'What must a new volunteer do before their first shift? Cite the relevant lines.'
zai-cli --session handbook 'Turn those requirements into a checklist I can print.' > checklist.md
```

The follow-up reuses the original model, instructions and completed turns. Each follow-up resends that history to Z.AI and can incur charges. The redirection writes the visible answer to `checklist.md`; status and usage messages stay on standard error.

### Turn a staged change into a commit subject

```bash
git diff --cached | zai-cli -m glm-5.3-flash \
  -s 'Write one commit subject based on the supplied diff. Use the imperative mood.' -- -
```

The final `-` reads the diff from standard input. This prints a proposed subject; you decide whether to use it. Check the staged diff before sending it, especially if it might contain credentials.

### Review related files together

From this repository’s root, ask for a review grounded in the actual source:

```bash
zai-cli -m glm-5.3-flash --role review -f src/chat.cpp -f src/sse.cpp -- \
  'Review how an interrupted response is handled. Cite file names and line numbers for each finding.'
```

Put `--` after the last filename so the CLI reads the next argument as your question. Repeat `-f` for each file or use a quoted glob such as `-f 'src/*.hpp'`. The CLI sends text with paths and line numbers. Each attachment can be up to 1 MiB, and the combined messages, including session history, can be up to 4 MiB. Use `-s @FILE` to load your own system instructions.

### Save a JSON object for a script

```bash
zai-cli -m glm-5.4 --json -f meeting-notes.md -- \
  'Return one JSON object with an action_items array. Give each item a task and an owner.' > actions.json
```

`--json` requests JSON mode on GLM-5.4 and the GLM-5.3 series. Describe the fields your script expects in the prompt. The CLI writes a response to stdout after it verifies that the completed answer is a JSON object. If validation fails, stdout stays empty and the saved answer is available at the path printed to stderr. Use `--json` with a single model. [Z.AI API contract and verification](ZAI_API.md)

## Models, aliases and groups

| Command | What it does |
| --- | --- |
| `zai-cli show` | Lists known model IDs using the saved catalog and built-in profiles. Works offline. |
| `zai-cli find --refresh` | Fetches the current model list for your key. A malformed response leaves the previous snapshot intact. |
| `zai-cli find flash` | Searches locally for matching model IDs. |
| `zai-cli show glm-5.4` | Shows the profile for one model and, after a refresh, whether your account catalog listed it. |
| `zai-cli save flash glm-5.3-flash` | Saves a shortcut so you can use `-m flash`. |
| `zai-cli list` | Lists saved aliases. An empty result means you haven’t saved any. |
| `zai-cli remove flash` | Removes that alias. |

To compare answers, save a group once, then ask it a question. A group sends **one potentially billed request per member**. Substitute models you have permission to use.

```bash
zai-cli group add reviewers glm-5.3,glm-5.3-flash
zai-cli -g reviewers -f proposal.md -- 'Which assumption should I verify first, and why?'
```

Each answer is labeled with the model that produced it. Use `group list` to see saved groups and `group remove reviewers` to delete one. With `--session NAME`, each member keeps its own conversation history.

A group session advances after every member finishes successfully and its answer is saved. After a partial failure, you can use the same session name. Each model resumes from the last completed group round. Answers and usage from the failed round remain on disk. Older group sessions resume from the initial sequence of user turns shared by all members.

## Costs, privacy and troubleshooting

- **What leaves your machine.** A question sends its prompt, attached text, system instructions and applicable session history to Z.AI. Choose files you’re comfortable sharing. The CLI keeps answers and session history as private plaintext under `$XDG_STATE_HOME/zai-cli` (normally `~/.local/state/zai-cli`), with mode 0700 directories and 0600 files. GLM-5.4 named sessions can retain provider reasoning for follow-ups. Reasoning stays out of the visible answer.
- **What a request cost.** Run `zai-cli spend --since today`, or use `7d`, `30d` or `all`. Estimates use reported token counts and the CLI’s price snapshot. Missing data appears as unknown. A damaged JSON line produces partial totals and exit 7. For actual charges, check your account. [Z.AI billing](https://z.ai/manage-apikey/billing) · [Published prices](https://docs.z.ai/guides/overview/pricing)
- **A listed model refuses a question.** The catalog establishes what Z.AI lists for your key. The completion endpoint decides whether that key can run a model. HTTP 403 with code `1220` means access was denied. HTTP 429 with code `1113` means insufficient balance or no applicable resource package. Check the key type and the specific error before retrying. [Z.AI error reference](https://docs.z.ai/api-reference/api-code) · [How Z.AI keys are billed](https://docs.z.ai/devpack/notice/api-key-management)
- **An answer stops early.** Partial text is kept separately. Only completed answers advance a session. The CLI never automatically repeats a completion. Check the saved answer and spending record before sending another request.
- **Reasoning and sampling.** GLM-5.4 and the GLM-5.3 series accept `-e low`, `-e high` and `-e max`. Use `--max-output-tokens N` to set a budget that includes reasoning. Set `--temperature` (0 to 1) or `--top-p` (0.01 to 1) to adjust sampling. `--no-sample` disables sampling and cannot be combined with either setting. Omit these sampling flags to use the provider defaults. [Z.AI Chat Completion reference](https://docs.z.ai/api-reference/llm/chat-completion)

Use `zai-cli --help` or a subcommand such as `zai-cli group add --help` for syntax. Use `--` before a question beginning with a dash or matching a command name. Terminal help uses color; set `NO_COLOR=1` for plain text or `CLICOLOR_FORCE=1` for a color-aware pager.

<details>
<summary>Exit codes for shell scripts</summary>

| Code | Meaning |
| --- | --- |
| 0 | Success |
| 1 | Internal error |
| 2 | Invalid command, input or unsupported option |
| 3 | Request refused locally, including a busy session |
| 4 | Unknown or ambiguous model or group |
| 5 | API, response validation or network failure |
| 6 | Incomplete answer |
| 7 | Configuration or local state error |
| 8 | Interrupted |
| 9 | Could not write the answer to stdout or confirm durable storage. Inspect saved data before retrying. |

</details>

## Test the build

From the project directory, use Node.js with native TypeScript support to run the offline suite:

```bash
./build.sh -DZAI_TESTS=ON
node tests/cli.mts
```

The tests use a local HTTP server, synthetic responses and a test credential, so they can run without a Z.AI account. For an offline build with headers in a custom location, pass `-DCLI11_INCLUDE_DIR=/path/to/include` and `-DJSON_INCLUDE_DIR=/path/to/include` to `build.sh`.

[MIT license](LICENSE)
