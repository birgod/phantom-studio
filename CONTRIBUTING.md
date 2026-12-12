# Contributing to Phantom Studio

Thank you for your interest in contributing. Please read this guide before
opening an issue or a pull request.

## Before you start

- Search the existing issues before opening a new one.
- For a new feature or a large change, open an issue first so that we can agree
  on the design before you write the code.

## Pull requests

- Keep each pull request to one topic.
- Format C++ code with clang-format, using the repository's `.clang-format`.
- Make sure the project builds and the tests pass (`ctest` in `build/`).

## Large files

Do not add large files to the repository, such as videos, trained models,
datasets or build outputs. Keep test data small. If your change needs a large
file, link to where it can be downloaded instead, or ask in an issue first.

## Dependencies

Do not add a dependency licensed under the GPL or the AGPL, including code
copied into the repository, even as an optional plugin. These licenses are
not compatible with the Apache License 2.0 under which Phantom Studio is
distributed. Prefer permissive licenses such as MIT, BSD or Apache 2.0. If
you are unsure whether a license is acceptable, ask in an issue first.

## Use of AI tools

Contributions made with the help of LLMs or other AI tools are welcome.
Whether or not you use them, you must understand every change you submit
and be able to explain it in your own words during review.

Large AI-generated changes may not be merged, because we cannot review
them thoroughly. Please split large changes into smaller pull requests,
or open an issue to discuss them first.

## License

By contributing, you agree that your contributions are licensed under the
[Apache License 2.0](LICENSE), the license of this project.
