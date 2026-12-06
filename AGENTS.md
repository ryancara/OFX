# Development principles

- Prioritise correctness, simplicity, maintainability and measured performance.
- Keep plugins independently buildable and independent of RawNode and other host applications.
- Reuse existing solutions where technically and legally appropriate. Document provenance and retain required notices.
- Use focused draft PRs with tests. Codex implements changes and Claude independently reviews correctness, simplicity, maintainability and regressions.
- Obtain owner approval before merging or adopting a repository licence.
- Avoid speculative infrastructure and premature abstractions. Check numerical behaviour and host contracts separately from real application compatibility.
