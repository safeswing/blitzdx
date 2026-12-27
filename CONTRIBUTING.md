Contributing to BlitzDX

Thank you for your interest in contributing to BlitzDX!

BlitzDX is an evolving continuation of the Blitz3D engine, focused on modernizing its rendering technology, compiler infrastructure, and runtime while preserving compatibility with its legacy foundations.

We welcome bug reports, improvements, documentation updates, and feature contributions.

Getting Started

Before contributing, please:

1. Read the project's "README" (README.md).
2. Check existing Issues and Pull Requests to avoid duplicate work.
3. Familiarize yourself with the project's architecture.
4. Make sure you understand which components your changes affect.

Development Environment

BlitzDX is primarily developed for Windows.

Recommended development tools include:

- Default Blitz3D tools
- However use v14.51 or v145 for MFC and ATL, it's build tools too.

Additional dependencies may be required depending on the component being modified.

Refer to the project's documentation and existing build configuration for component-specific requirements.

Areas of Contribution

Contributions are welcome across several areas:

Graphics and Rendering

- DirectX 12 rendering improvements.
- DirectX 7 compatibility and maintenance.
- Rendering performance optimizations.
- Post-processing effects.
- Graphics bug fixes.

Compiler and Runtime

- Compiler improvements.
- x64 architecture development.
- Runtime stability and compatibility.
- Code generation and optimization.
- Bug fixes in existing functionality.

IDE and Development Tools

- IDE improvements.
- Editor usability.
- Debugging and profiling features.
- Development workflow improvements.

Documentation

- API documentation.
- Build instructions.
- Tutorials and examples.
- Technical explanations.

Development Guidelines

To maintain consistency and stability, please follow these guidelines:

- Preserve existing functionality whenever possible.
- Avoid unnecessary changes to unrelated components.
- Keep DX7 and DX12 backend implementations properly separated.
- Avoid introducing regressions in legacy functionality.
- Follow the existing coding conventions.
- Prefer focused changes over large, unrelated modifications.
- Document new features and significant behavioral changes.
- Do not claim compatibility or functionality that has not been tested.

When modifying compiler or runtime components, consider compatibility with existing Blitz3D applications.

Reporting Bugs

Before opening a bug report:

1. Check whether the issue has already been reported.
2. Verify that the problem can be reproduced.
3. Include your BlitzDX version and development environment.

A useful bug report should include:

- A clear description of the problem.
- Steps to reproduce it.
- Expected behavior.
- Actual behavior.
- Relevant error messages or logs.
- Screenshots when applicable.

Use the repository's Bug Report issue template when available.

Suggesting Features

Feature suggestions are welcome.

When proposing a feature, explain:

- What the feature should do.
- Why it would be useful.
- Which part of BlitzDX it affects.
- Potential compatibility or performance considerations.

Use the Feature Request issue template when available.

Pull Request Guidelines

Before submitting a Pull Request:

1. Make sure your changes are tested.
2. Keep your changes focused on one objective.
3. Describe what you changed and why.
4. Mention related Issues.
5. Include relevant screenshots or logs when applicable.
6. Update documentation when necessary.

Pull Requests should include a clear description of the changes and any known limitations.

Please avoid submitting unfinished features as completed implementations.

Code Quality and Compatibility

BlitzDX aims to maintain a balance between modern engine development and compatibility with its existing foundations.

Contributors should take particular care when modifying:

- Rendering backends.
- Compiler and code-generation systems.
- Runtime interfaces.
- Existing Blitz3D functionality.
- Shared engine components.

Changes affecting multiple subsystems should be discussed before implementation.

Community Standards

All contributors are expected to follow our "Code of Conduct" (CODE_OF_CONDUCT.md).

Respectful communication and constructive technical discussions are essential to maintaining a healthy development community.

Questions and Support

For questions, bug reports, feature suggestions, and development discussions, use the repository's GitHub Issues and Discussions sections.

Thank you for helping improve BlitzDX!

BlitzDX Development Team
