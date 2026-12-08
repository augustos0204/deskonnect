// SPDX-License-Identifier: MIT
export default {
  branches: ['main', {name: 'develop', channel: 'beta', prerelease: 'beta'}],
  tagFormat: 'deskonnect-v${version}',
  plugins: [
    '@semantic-release/commit-analyzer',
    '@semantic-release/release-notes-generator',
    ['@semantic-release/npm', {pkgRoot: 'dist/npm-release'}],
  ],
};
