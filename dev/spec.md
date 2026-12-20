
starlight.rs type status bar, aimed at working with agents, in c++

show 

<onechar>/<onechar>/dirname | branch | status (n commits ahead or behind) | harness 1 (say opencode) / session1[id, for example o1, active or done graphic herdr style] / session2 [o2] | harness 2 (pi) .. / session1 [p1]   ... grok codex claude etc

facilitate workflow where user works in terminal, edits a file and then goes


hb o1.p (the planner of the o1 session) file <filename> (the file to pass to it)
                                         msg <message> (the message to pass to it) 
                                         
use treeparsepp to build it

mock it up first to iterate what it looks like

look only in local dir

# great job so far

allow starting sessions through hb, have a shorthand for e.g. opencode sessions with different planner and builder models 
same with pi grok claude codex 


# opencode profiles
- p ds 41 flash, b ds 41 flash
- p minimax m4, b ds 41 flash
- p glm 5.4 , b glm 5.3 flash

# grok 
- both p and b on 4.7

# open
hb open o1 opens that session's CLI: opencode --session <id>. Other harnesses resume by id, or herdr-core attach when the session only has a managed terminal. 

# goose
- single model: builder (or the only model) → GOOSE_MODEL; provider/model shorthand also sets GOOSE_PROVIDER
- start: goose session --name <label> (always named, so open can resume by name)
- discovery: ~/.local/share/goose/sessions/sessions.db → gs1, gs2, …; newest active while a goose process runs in the dir
- open: goose session --resume --session-id <id>, or --resume --name <label>