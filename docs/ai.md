# How AI is used and tested

The xirefined addons are written by AI and directed by a person. This page is the same in all seven: xihdui, ximap, xirange, xiperf, xiwide, imguiscale and xikeys.

## Who does what

Claude, made by Anthropic, writes the code, the tests and most of the documentation. It also runs most of the tests and measurements. Its commits carry its name.

The maintainer decides what gets made, what is good enough and what is released. They use the addons in the game and send back what looks or works wrong. They judge the results, and don't review the code line by line. That puts more weight on testing.

## The idea behind the testing

AI can write code that looks right and isn't, and sound sure of it. So its word isn't proof. These are the rules the work is held to:

- **Measure, don't guess.** Facts about the game are read from the game, such as how long an animation takes or which picture a menu draws. In imguiscale, the same goes for Ashita and its windows.
- **Report what didn't work.** A change that doesn't hold up when measured is dropped, and the result is reported as it was. xiperf lists [fixes it tried and left out](https://github.com/xirefined/xiperf/blob/main/TECHNICAL.md#not-shipped), with the reasons.
- **Say what wasn't tested.** Each README names the setups that haven't been tested yet.

## How changes are tested

**In all seven addons:**

- Automated tests run on GitHub for every push and pull request, and again before a release.
- Where a test can show a bug, the fix should add one that fails before it and passes after. Not every past fix has one.
- Changes you can see or feel are tried in the game where possible. Automated play happens only on a private test server, never on the live game.
- Riskier code gets a second review from a separate AI session that didn't write it.

**In some of them:**

- **xihdui:** before a change to its code or art reaches main, recorded game screens are replayed through it and compared with pictures the maintainer approved. A difference stops the change until it's fixed or the maintainer approves it. A fix to something drawn wrong should add its screen to the set.
- **ximap:** recorded screens are replayed here too, to check where the map and its parts are drawn.
- **xiperf:** speed is compared with a fix on and off, in the same game and the same scene. You can run that comparison yourself with `/xp bench`.

Tests miss things. If something is wrong, please report it on the addon's Issues page.

## Pictures

No picture in the addons or their READMEs was generated or enlarged by an AI model. They come from fonts, licensed pictures, Square Enix's pictures, and shapes drawn by code the AI wrote. Anything enlarged was enlarged by ordinary resizing.

xihdui lists where each of its pictures comes from in its [ASSETS.md](https://github.com/xirefined/xihdui/blob/main/ASSETS.md), and ximap in [its own](https://github.com/xirefined/ximap/blob/main/ASSETS.md). The other five hold no pictures but the screenshots in xiwide's and imguiscale's READMEs. The name and buttons at the top of each README are drawn by code.

## Your contributions

Code written with AI is accepted if you say so and have run it. Pictures generated or enlarged by an AI model are not.
