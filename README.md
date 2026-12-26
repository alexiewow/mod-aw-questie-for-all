# AlexieWoW Questie and Playerbots integration

QP.1 checks module registration, configuration loading and logging.
It sends no addon messages and changes no quest or database state.
Playerbots may remain disabled for this stage.

## Build and configuration

Use the directory name `mod-aw-questie-playerbots` under the core's
`modules` directory. The generated loader calls
`Addmod_aw_questie_playerbotsScripts`. Reconfigure after adding the module.
For an AW development build, explicitly select `--mod-set=all` to replace
any previously saved module selection.

The configuration template is `conf/aw_questie_playerbots.conf.dist`.
The option `AWQuestiePlayerbots.Enabled` defaults to 0. AW enables it on
Bloodworks through its server-specific policy during full conformance.

## Acceptance

After installation and full conformance, check the worldserver log for
`AWQuestiePlayerbots QP.1 initialised - enabled (configuration only)`.
A configuration reload reports the new setting with `reloaded`.
The next milestone is a synthetic Questie message to a test client.
