# Spokenloom accessibility checklist

Accessibility is a release gate, not a polish task. Spokenloom must be usable without sight and without a mouse. A successful compiler run does not prove screen-reader accessibility.

## Native control structure

The main window hosts its controls in a native Win32 dialog template. The application message loop passes keyboard messages through the Windows dialog manager for the modeless dialog. This is intended to provide the same standard focus and label behaviour as the Options dialog.

Use standard Windows controls only: menus, static labels, combo boxes, multiline edit controls, and push buttons. Avoid custom-painted controls for any task-critical interaction.

The Options setting **Show the editable text area on the main window** controls whether the text editor appears. When it is off, users load source text through **File > Open book...**. The hidden editor continues to hold the loaded text for conversion; it is not part of the keyboard focus order while hidden.

## Manual NVDA regression procedure

Run this procedure on a supported Windows machine with NVDA enabled. Repeat it after changes to window layout, controls, menus, focus handling, or voice discovery. Where available, repeat the core name, role, and focus checks with Windows Narrator and JAWS as secondary screen-reader checks.

1. Launch Spokenloom. NVDA should announce the application window and move focus to the speech-voice selector. Use NVDA+Insert+B to review the window contents; the selected SAPI voice must have a real or explicit fallback name, never a generic “Unnamed SAPI voice” label.
2. Use Tab and Shift+Tab. The visible focus order should be speech voice, text editor, Create audio, and Cancel conversion. Disabled controls must be announced as unavailable and skipped or handled according to normal Windows behaviour.
3. Use the speech-voice selector with arrow keys. NVDA should announce the selected voice name and its provider (the SAPI 5 vendor where registered, or Windows OneCore). The selector itself must have the name “Speech voice”.
4. Move to the text editor. NVDA should identify it as a multiline edit control with the name “Text to read”. Type, select, and review text using normal edit-control keyboard commands.
5. Use Alt+F to open the File menu, then activate Open book. Test TXT, DOCX and EPUB, and verify clear errors for documents requiring an unavailable Windows IFilter. The standard file dialog must be keyboard-operable. After loading a file, NVDA should announce that the file loaded and whether the text editor is visible.
6. Open File > Options. Tab through every control, including the labelled Default output folder edit box and Browse button. Names, roles, current values, checkbox state, and validation messages must be announced. Set a valid folder, save, reopen Options and check it was retained. Escape or Cancel must leave settings unchanged.
7. Toggle the editor setting off and accept, including when focus was previously in the text editor. Focus must return to the Speech voice selector. Tab and Shift+Tab must continue to work; the hidden editor must be absent from the focus order. File > Open book must still load the document, and the status control must announce that the document is ready for conversion.
8. Reopen Options, turn the editor back on, and accept. Focus must again return to Speech voice. The text editor should reappear in the correct Tab order and retain the loaded text.
9. Start a short conversion. A visible native progress bar and the label “Conversion progress” must appear. NVDA must receive progress-value change events and readable status announcements at useful milestones. The bar may begin in an indeterminate marquee state while SAPI renders the first segment, then show approximate text-completion progress. It must reach 100 percent only after the selected audio format has been finalised.
10. Test a short conversion using SAPI 5, then repeat using an installed Windows OneCore voice. NVDA must identify the selected provider and voice. Both must produce the selected MP3 or Ogg Opus output, with readable progress and completion feedback; OneCore uses its Windows default speaking rate in this first integration.
11. Test the Cancel button during a longer conversion. NVDA must announce the cancellation state; the bar must stop and show a paused/error state as appropriate. Errors must be exposed through readable text and a standard message box. On success, a standard notification titled “Conversion complete” must announce that the selected audio file was saved.
12. Start a batch from File > Convert multiple books... and select several books. NVDA must announce the current item and batch progress without speaking every small chunk. Confirm the files are converted one at a time, the final summary announces success and failures, and Cancel stops the active file without deleting completed files.
13. Repeat the test after resizing the window. Controls must remain visible, correctly labelled, and keyboard-reachable.
## Required announcement behaviour

- The application and main window have a meaningful title.
- Every focusable control has a meaningful accessible name and standard Windows role.
- The selected speech voice is distinguishable by provider/vendor and voice name. SAPI 5 vendor text is read from the registered voice token's Attributes key when present. If a SAPI registration omits its Name value, Spokenloom tries the SAPI token description and then shows an explicit registration-token fallback; it must never show the generic text “Unnamed SAPI voice”.
- Focus must be visible and predictable. The first main-window focus target is the speech-voice selector.
- Dynamic status text must notify accessibility clients when it changes.
- When UI Automation live-region registration is unavailable, retain the status control handle and send an MSAA `EVENT_OBJECT_NAMECHANGE` fallback. The Windows accessibility probe covers both the normal polite live-region event and this fallback path.
- The conversion progress control must expose its standard Windows progress-bar role and changing value; its adjacent visible label is “Conversion progress”.
- Progress status announcements are throttled to useful milestones so NVDA is not flooded with a message for every small text segment.
- Successful single MP3 or Ogg Opus conversion displays a standard Windows information notification titled “Conversion complete”; the notification includes the saved file path. If a default output folder is set, no Save As dialog should interrupt the conversion. After dismissing it, focus is explicitly restored to an enabled main-dialog control so IsDialogMessage continues to handle Tab and Shift+Tab.
- Standard menu mnemonics and dialog keyboard behaviour must work.
- Hiding the editor must remove it from the accessible focus sequence, not merely cover it visually.
- Error, completion, cancellation, and validation feedback must be available as text, not colour alone.

## Test status

The automated Windows build exercises TXT, DOCX and EPUB extraction and checks corrupt ZIP rejection. The accessibility runtime probe also instantiates the real main-dialog resource and checks its UI Automation names, roles, keyboard focusability, Tab order, and hidden-editor navigation. Windows IFilter availability for DOC/PDF depends on the runner. Automated UIA checks cannot certify actual NVDA speech or user experience. Record manual NVDA testing separately before calling an accessibility milestone complete.


## Speech service discovery dialog

The **File > Configure speech service...** dialog includes a keyboard-operable **Check service / load models** button and editable Model and Voice combo boxes.

Manual NVDA regression steps:

1. Open the dialog and use Tab / Shift+Tab to reach the Base URL, Check service, Model, Voice, Instructions, speed, API key, and Save controls. Confirm each control has its visible label, correct role and current value.
2. Move to **Check service / load models** and activate it with Space or Enter. Confirm NVDA announces the checking status and then the result in the polite live region.
3. With a local Ollama server, confirm the Model selector is populated from the model list. Select a model that reports the `speech` capability and check again. Confirm the Voice selector lists the reported voices and that an available default voice can be selected.
4. For a confirmed Ollama speech model, verify that variable-speed and custom-instructions controls are disabled and explained by the status text. Do not infer support from a model name alone.
5. Select an Ollama model that does not report `speech`. Confirm the status says it is not speech-capable and that Save does not enable that model as a speech provider.
6. Configure a llama.cpp server with a TTS-capable model. When `/props?model=...` reports named voices, confirm the Voice selector contains those exact names and no invented entries. Then test a model whose `architecture.output_modalities` includes `audio` but whose `/props` response has no named voices: NVDA must announce that the Voice field may stay blank to use the model default; leave it blank, save, and verify that a short conversion uses the server's default voice. Confirm custom instructions are disabled because llama.cpp ignores them, and the status explains that adjustable speed depends on the model.
7. Test an OpenAI-compatible service that exposes neither Ollama nor llama.cpp speech metadata. Confirm the result says capability is unknown, not unsupported, and that manual model/voice entry remains operable.
8. After a successful check, Tab from the Model selector through Voice to Save. Confirm the check result is retained and saving does not silently restore unsupported controls.
9. Change the service URL or selected model. Confirm the previous capability result is invalidated, generic controls are re-enabled, and the user is prompted to check again.
10. Confirm a typed API key is never announced or displayed as plain text. A saved credential must remain in Windows Credential Manager and the key must not appear in ordinary preferences.
11. Confirm the status message can be reached with the screen reader's object navigation, and that no discovery action requires a mouse.
12. On a PC with Ollama running, open the dialog and confirm NVDA announces that Ollama was found on this PC. Confirm the endpoint-scope text says “This PC”, not “private network”.
13. Activate **Scan local network** using the keyboard. NVDA should announce that only the current private Wi-Fi/Ethernet IPv4 segment is being checked, then announce the number of servers found or a useful no-results/error message.
14. Inspect the discovered-server combo. Each entry must clearly distinguish Ollama on this PC from Ollama on a private-network device. Selecting an entry must announce its endpoint scope.
15. Select a private-network server. Confirm the warning identifies that it is another device and that book text will be sent there. The default action must be No; cancelling must leave the service unchanged.
16. Enter a public IP or an unclassified hostname. Confirm the scope text calls it remote/unclassified, plain HTTP is rejected, and HTTPS plus an API key are required. Enter a private RFC1918 address and confirm it is identified as private LAN/VPN rather than public internet.

A passing automated build does not replace these manual NVDA checks. The network discovery uses finite timeouts, but the current Check action runs synchronously in the dialog; assess responsiveness with both a fast local service and an unavailable endpoint.


### Automated main-dialog UI Automation

The Windows accessibility runtime test now instantiates the same `IDD_MAIN_CONTENT` dialog resource used by the application. The initial run exposed an important naming defect: the progress bar inherited the dynamic percentage label as its UIA name. The dialog resource has been reordered so “Conversion progress:” immediately precedes the progress bar; the probe checks the bar retains that name as the percentage changes. Run #161 passed the corrected UIA assertions on Windows Server 2022 and `windows-latest`, including changing the percentage to 75% while confirming the progress bar keeps its descriptive name. This check does not replace the manual NVDA regression checklist above.


### Options and Speech Service dialog UIA tests

Run #163 passed the runtime probe for the real Options and Speech Service dialog resources on Windows Server 2022 and `windows-latest`. Control names/roles and keyboard Tab sequences passed, and the API-key editor is identified as a password by both UI Automation and native `ES_PASSWORD` style. The test does not save preferences, enter a credential or contact a speech service. Manual NVDA review is still required.
