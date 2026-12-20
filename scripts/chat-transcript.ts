/**
 * The interactive chat's stderr, read back by scripts that drive it with
 * piped input. Before each message the chat prints "\n<role> > " (src/chat.c,
 * the role from papel_marca: "[dev]", "[PRODUÇÃO]", "[conservador]"); older
 * builds printed a bare "\n> ". A turn's notices follow its prompt.
 */
const PROMPT = /\n(?:\[[^\]\n]+\] )?> /;

/** The text before the first prompt, then what followed each prompt, in order. */
export function turnSegments(stderr: string): string[] {
  return stderr.split(PROMPT);
}
